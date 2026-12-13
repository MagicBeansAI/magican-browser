// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/assist_generate.h"

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <utility>

#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "chrome/browser/magican/credential/credential_engine_snapshot.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/helpers/desktop_duties.h"
#include "chrome/browser/magican/helpers/wire.h"
#include "chrome/browser/magican/host/token_files.h"
#include "chrome/browser/magican/menus/contextual_assist_control.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "crypto/hash.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::helpers {
namespace {

constexpr char kCatalog[] = "/api/magician/v2/contextual-writing/catalog";
constexpr char kActions[] = "/api/magician/v2/contextual-writing/actions";
constexpr char kActionsStream[] =
    "/api/magician/v2/contextual-writing/actions/stream";
constexpr char kDeliveries[] = "/api/magician/v2/contextual-writing/deliveries";
constexpr char kSkills[] = "/api/magician/v2/skills";
constexpr char kCaptureSelection[] = "/api/magician/v2/notes/capture-selection";
constexpr size_t kMaxAssistMetadataBytes = 4096;
constexpr size_t kMaxPersonalityBytes = 256;
constexpr size_t kMaxPersonalities = 128;

struct Engine {
  GURL url;
  credential::EngineSessionTag tag;
  uint64_t credential_generation;
  uint64_t host_generation;
};

std::optional<GURL> SelectedEngine() {
  auto config = settings::ReadConfigFile(
      settings::ConfigPathForHome(base::GetHomeDir(), "macos"));
  auto voice = config ? settings::ReadVoiceSettings(*config) : std::nullopt;
  auto assist = config ? settings::ReadAssistPolicy(*config) : std::nullopt;
  if (!voice || !assist || !assist->enabled) {
    return std::nullopt;
  }
  GURL url(voice->engine_origin);
  if (!url.SchemeIsHTTPOrHTTPS() ||
      !credential::ParseApiOrigin(voice->engine_origin)) {
    return std::nullopt;
  }
  return url;
}

std::optional<std::string> ReadBearer(const credential::ApiOrigin& origin) {
  auto keychain = credential::CreateLoginKeychain();
  auto blob = keychain->Read(credential::kEngineSessionService,
                             credential::EngineKeychainAccount(origin));
  if (!blob.has_value() || !*blob) {
    return std::nullopt;
  }
  auto bearer = credential::DecodeEngineSession(origin, **blob);
  std::ranges::fill(base::span(**blob), '\0');
  if (!bearer.has_value() || !*bearer || (**bearer).empty()) {
    return std::nullopt;
  }
  return std::move(**bearer);
}

std::optional<credential::EngineSessionTag> ReadTag(const GURL& url) {
  const auto origin = credential::ParseApiOrigin(url.spec());
  auto bearer = origin ? ReadBearer(*origin) : std::nullopt;
  if (!bearer) {
    return std::nullopt;
  }
  const auto tag = crypto::hash::Sha256(*bearer);
  std::ranges::fill(base::span(*bearer), '\0');
  return tag;
}

std::optional<GURL> AssistEngineOrigin() {
  auto config = settings::ReadConfigFile(settings::ConfigPathForHome(
      base::GetHomeDir(), "macos"));
  auto voice = config ? settings::ReadVoiceSettings(*config) : std::nullopt;
  if (!voice) {
    return std::nullopt;
  }
  GURL url(voice->engine_origin);
  if (!url.SchemeIsHTTPOrHTTPS() ||
      !credential::ParseApiOrigin(voice->engine_origin)) {
    return std::nullopt;
  }
  return url;
}

std::optional<base::DictValue> Fetch(const Engine& engine,
                                    const AssistValidity& current,
                                    std::string_view path,
                                    std::optional<base::DictValue> body) {
  if (path == kDeliveries &&
      (engine.host_generation == 0 ||
       host::HostGatewayServingGeneration() != engine.host_generation ||
       !host::BrowserOwnsHostGateway(host::ResolveGatewayRuntimeRoot()))) {
    return std::nullopt;
  }
  if (SelectedEngine() != engine.url) {
    return std::nullopt;
  }
  auto origin = credential::ParseApiOrigin(engine.url.spec());
  if (!origin) {
    return std::nullopt;
  }
  std::optional<std::string> json;
  if (body) {
    json = base::WriteJson(*body);
    if (!json || json->size() > credential::kMaxRequestBodyBytes) {
      return std::nullopt;
    }
  }
  auto bearer = ReadBearer(*origin);
  if (!bearer) {
    return std::nullopt;
  }
  if (crypto::hash::Sha256(*bearer) != engine.tag) {
    std::ranges::fill(base::span(*bearer), '\0');
    return std::nullopt;
  }
  credential::OutboundHttp request;
  request.url = url::Origin::Create(engine.url).Serialize() + std::string(path);
  request.method = json ? "POST" : "GET";
  request.has_body = json.has_value();
  request.headers.emplace_back("authorization", "Bearer " + *bearer);
  std::ranges::fill(base::span(*bearer), '\0');
  if (json) {
    request.headers.emplace_back("content-type", "application/json");
    if (path == kActions) {
      request.headers.emplace_back("x-workspace", "default");
    }
    request.body = std::move(*json);
  }
  if (current && !current.Run()) {
    std::ranges::fill(base::span(request.headers.front().second), '\0');
    return std::nullopt;
  }
  const bool panel = path == kSkills || path == kCaptureSelection;
  auto transport = panel ? credential::CreateUrlSessionTransportForBudget(
                               base::Seconds(5))
                         : credential::CreateUrlSessionTransportForAssist();
  auto response = transport->Send(request);
  std::ranges::fill(base::span(request.headers.front().second), '\0');
  if (!response || response->status < 200 || response->status >= 300 ||
      SelectedEngine() != engine.url || ReadTag(engine.url) != engine.tag ||
      (current && !current.Run())) {
    return std::nullopt;
  }
  return base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
}

class AssistSseReader {
 public:
  bool OnChunk(std::string_view chunk,
               const AssistValidity& current,
               const AssistDraftDelta& emit_delta) {
    if (failed_ || chunk.size() > credential::kMaxResponseBodyBytes ||
        pending_.size() > credential::kMaxResponseBodyBytes - chunk.size()) {
      failed_ = true;
      return false;
    }
    pending_.append(chunk);
    while (const auto block = TakeBlock()) {
      if (!ParseBlock(*block, current, emit_delta)) {
        failed_ = true;
        return false;
      }
    }
    if (pending_.size() > 64 * 1024) {
      failed_ = true;
      return false;
    }
    return !failed_;
  }

  std::optional<base::DictValue> TakeDone() {
    if (failed_ || !pending_.empty() || !done_) {
      return std::nullopt;
    }
    return std::move(done_);
  }

 private:
  std::optional<std::string> TakeBlock() {
    const size_t lf = pending_.find("\n\n");
    const size_t crlf = pending_.find("\r\n\r\n");
    const bool use_crlf = crlf != std::string::npos &&
                          (lf == std::string::npos || crlf < lf);
    const size_t end = use_crlf ? crlf : lf;
    if (end == std::string::npos) {
      return std::nullopt;
    }
    const size_t delimiter_size = use_crlf ? 4 : 2;
    std::string block = pending_.substr(0, end);
    pending_.erase(0, end + delimiter_size);
    return block;
  }

  bool ParseBlock(std::string_view block,
                  const AssistValidity& current,
                  const AssistDraftDelta& emit_delta) {
    std::string event;
    std::string data;
    size_t start = 0;
    while (start <= block.size()) {
      const size_t end = block.find('\n', start);
      std::string_view line = block.substr(
          start, end == std::string_view::npos ? block.size() - start
                                               : end - start);
      if (!line.empty() && line.back() == '\r') {
        line.remove_suffix(1);
      }
      if (line.starts_with("event:")) {
        event = std::string(base::TrimString(
            line.substr(6), " \t", base::TRIM_ALL));
      } else if (line.starts_with("data:")) {
        if (!data.empty()) {
          data.push_back('\n');
        }
        std::string_view value = line.substr(5);
        if (!value.empty() && value.front() == ' ') {
          value.remove_prefix(1);
        }
        data.append(value);
      }
      if (end == std::string_view::npos) {
        break;
      }
      start = end + 1;
    }
    if (event.empty() || data.empty()) {
      return true;
    }
    auto parsed = base::JSONReader::ReadDict(data, base::JSON_PARSE_RFC);
    if (!parsed) {
      return false;
    }
    if (event == "delta") {
      const std::string* turn = parsed->FindString("chat_turn_id");
      const std::string* delta = parsed->FindString("delta");
      if (!turn || turn->empty() || !delta || delta->empty()) {
        return false;
      }
      if (chat_turn_id_.empty()) {
        chat_turn_id_ = *turn;
      } else if (chat_turn_id_ != *turn) {
        return false;
      }
      if (!current.Run()) {
        return false;
      }
      return !emit_delta || emit_delta.Run(*turn, *delta);
    }
    if (event == "done") {
      if (done_) {
        return false;
      }
      done_ = std::move(*parsed);
      return true;
    }
    if (event == "error") {
      return false;
    }
    return true;
  }

  std::string pending_;
  std::string chat_turn_id_;
  std::optional<base::DictValue> done_;
  bool failed_ = false;
};

std::optional<base::DictValue> FetchStream(
    const Engine& engine,
    const AssistValidity& current,
    std::string_view path,
    base::DictValue body,
    AssistDraftDelta emit_delta) {
  if (path != kActionsStream || !current.Run() ||
      credential::EngineSessionGeneration() != engine.credential_generation ||
      SelectedEngine() != engine.url) {
    return std::nullopt;
  }
  auto origin = credential::ParseApiOrigin(engine.url.spec());
  auto json = base::WriteJson(body);
  auto bearer = origin ? ReadBearer(*origin) : std::nullopt;
  if (!origin || !json || json->size() > credential::kMaxRequestBodyBytes ||
      !bearer || crypto::hash::Sha256(*bearer) != engine.tag) {
    if (bearer) {
      std::ranges::fill(base::span(*bearer), '\0');
    }
    return std::nullopt;
  }
  credential::OutboundHttp request;
  request.url = url::Origin::Create(engine.url).Serialize() + std::string(path);
  request.method = "POST";
  request.has_body = true;
  request.body = std::move(*json);
  request.headers.emplace_back("authorization", "Bearer " + *bearer);
  std::ranges::fill(base::span(*bearer), '\0');
  request.headers.emplace_back("content-type", "application/json");
  request.headers.emplace_back("accept", "text/event-stream");
  request.headers.emplace_back("x-workspace", "default");

  AssistSseReader reader;
  auto transport = credential::CreateUrlSessionStreamingTransportForAssist();
  auto response = transport->SendStreaming(
      request, base::BindRepeating(
                  [](AssistSseReader* reader, AssistValidity current,
                     AssistDraftDelta emit_delta, Engine engine,
                     std::string_view chunk) {
                    return current.Run() &&
                           credential::EngineSessionGeneration() ==
                               engine.credential_generation &&
                           SelectedEngine() == engine.url &&
                           reader->OnChunk(chunk, current, emit_delta);
                  },
                  base::Unretained(&reader), current, engine,
                  std::move(emit_delta)));
  std::ranges::fill(base::span(request.headers.front().second), '\0');
  if (!response || response->status < 200 || response->status >= 300 ||
      SelectedEngine() != engine.url || ReadTag(engine.url) != engine.tag ||
      !current.Run()) {
    return std::nullopt;
  }
  const auto content_type = std::ranges::find_if(
      response->headers, [](const auto& header) {
        return header.first == "content-type";
      });
  if (content_type == response->headers.end() ||
      !base::StartsWith(content_type->second, "text/event-stream",
                        base::CompareCase::INSENSITIVE_ASCII)) {
    return std::nullopt;
  }
  return reader.TakeDone();
}

std::string ValueOr(const base::DictValue& from,
                    std::string_view field,
                    std::string_view fallback) {
  const auto* value = from.FindString(field);
  return std::string(value && !value->empty() ? std::string_view(*value)
                                              : fallback);
}

std::string_view TargetKind(std::string_view state) {
  if (state == "selection" || state == "selection-field") {
    return "selected_text";
  }
  if (state == "draft") {
    return "field_text";
  }
  return state == "page-context" ? "page_url" : "screen_context";
}

std::string SessionKey(std::string_view source) {
  std::string slug;
  for (char character : source) {
    if (base::IsAsciiAlphaNumeric(character)) {
      slug.push_back(base::ToLowerASCII(character));
    } else if (!slug.empty() && slug.back() != '-') {
      slug.push_back('-');
    }
  }
  if (!slug.empty() && slug.back() == '-') {
    slug.pop_back();
  }
  return "contextual-writing:" + slug;
}

AssistConnection ConnectToEngineWithFence(AssistValidity current) {
  const auto origin = SelectedEngine();
  auto tag = origin ? ReadTag(*origin) : std::nullopt;
  if (!tag) {
    return {};
  }
  const Engine engine{*origin, *tag,
                      credential::EngineSessionGeneration(),
                      host::HostGatewayServingGeneration()};
  return {base::BindRepeating(&Fetch, engine, current),
          base::BindRepeating(&FetchStream, engine, std::move(current))};
}

AssistConnection ConnectToEngine() {
  return ConnectToEngineWithFence({});
}

struct PreparedAction {
  AssistFetch fetch;
  AssistStream stream;
  base::DictValue action;
};

std::optional<PreparedAction> SelectAction(
    base::OnceCallback<AssistConnection()> connect,
    std::string state,
    std::string action_id) {
  auto connection = std::move(connect).Run();
  if (!connection.fetch || !connection.stream) {
    return std::nullopt;
  }
  auto catalog = connection.fetch.Run(kCatalog, std::nullopt);
  const auto* states = catalog ? catalog->FindList("states") : nullptr;
  if (!states) {
    return std::nullopt;
  }
  for (const auto& entry : *states) {
    const auto* dict = entry.GetIfDict();
    if (!dict || ValueOr(*dict, "id", "") != state) {
      continue;
    }
    const auto* actions = dict->FindList("actions");
    if (!actions) {
      break;
    }
    for (const auto& data : *actions) {
      const auto* action = data.GetIfDict();
      if (action && ValueOr(*action, "id", "") == action_id &&
          action->FindString("label") && action->FindString("intent") &&
          !action->FindBool("opensHud").value_or(true)) {
        return PreparedAction{std::move(connection.fetch),
                              std::move(connection.stream), action->Clone()};
      }
    }
    break;
  }
  return std::nullopt;
}

std::optional<ContextualAssistCaptureTarget> CaptureTarget(
    const base::DictValue& probe) {
  auto tab = probe.FindInt("tabId");
  auto document = ValueOr(probe, "documentId", "");
  auto origin = ValueOr(probe, "documentOrigin", "");
  auto browser = ValueOr(probe, "browser", "");
  if (!tab || *tab <= 0 || document.empty() || origin.empty() ||
      browser.empty()) {
    return std::nullopt;
  }
  return ContextualAssistCaptureTarget{*tab, std::move(document),
                                       std::move(origin), std::move(browser)};
}

std::optional<AssistOutcome> Execute(PreparedAction selected,
                                     base::DictValue probe,
                                     std::string personality,
                                     std::string prompt,
                                     std::optional<base::DictValue> capture,
                                     AssistValidity still_current,
                                     AssistDraftDelta emit_draft_delta) {
  if (!still_current.Run()) {
    return std::nullopt;
  }
  const std::string& state = *probe.FindString("state");
  const bool requires_image =
      selected.action.FindBool("requiresScreenshot").value_or(false);
  const std::string page_url = ValueOr(probe, "tabUrl", "");
  const std::string root = url::Origin::Create(GURL(page_url)).Serialize();
  if (root == "null") {
    return std::nullopt;
  }
  const std::string text = ValueOr(probe, "contextText", "");
  const auto source = "site:" + root;
  auto request =
      base::DictValue()
          .Set("prepareFeedDelivery", true)
          .Set("action", selected.action.Clone())
          .Set("context",
               base::DictValue()
                   .Set("state", state)
                   .Set("personality", personality)
                   .Set("app", "Magican Browser")
                   .Set("windowTitle", ValueOr(probe, "tabTitle", ""))
                   .Set("url", page_url)
                   .Set("frameUrl", ValueOr(probe, "frameUrl", ""))
                   .Set("contextText", text)
                   .Set("hasContextText", !text.empty()))
          .Set("routing",
               base::DictValue()
                   .Set("agentId", "writing-assistant")
                   .Set("sourceKind", "site")
                   .Set("sourceKey", source)
                   .Set("sessionKey", SessionKey(source))
                   .Set("rootUrl", root)
                   .Set("targetTextKind", TargetKind(state))
                   .Set("actionIntent", *selected.action.FindString("intent"))
                   .Set("personality", personality));
  if (!prompt.empty()) {
    request.Set("userPrompt", std::move(prompt));
  }
  if (requires_image) {
    const auto* image = capture ? capture->FindString("imageB64") : nullptr;
    if (!image || image->empty()) {
      return std::nullopt;
    }
    request.Set(
        "visualContext",
        base::DictValue().Set(
            "screenshot",
            base::DictValue()
                .Set("policy", "required")
                .Set("source", "chrome_visible_tab")
                .Set("required", true)
                .Set("reason", "writing_action_needs_visible_tab_context")
                .Set("degraded", false)));
    request.Set("screenshot",
                base::DictValue()
                    .Set("imageB64", *image)
                    .Set("mimeType", "image/png")
                    .Set("captureMode", "chrome_visible_tab")
                    .Set("source", "chrome_visible_tab")
                    .Set("degraded", false)
                    .Set("browserTabId", *probe.FindInt("tabId")));
  }
  auto result = selected.stream.Run(kActionsStream, std::move(request),
                                    std::move(emit_draft_delta));
  if (!result || !result->FindString("status")) {
    return std::nullopt;
  }
  const bool draft_ready = result->FindString("draftText") &&
                           !result->FindString("draftText")->empty();
  result->Set("message",
              draft_ready ? "Draft ready." : "Writing request accepted.");
  result->Set("action", std::move(selected.action));
  base::OnceClosure acknowledge_delivery;
  if (auto receipt = result->Extract("feedDeliveryReceipt")) {
    if (const auto* token = receipt->GetIfString();
        draft_ready && *result->FindString("status") == "draft_ready" &&
        token && base::Uuid::ParseLowercase(*token).is_valid()) {
      acknowledge_delivery = base::BindOnce(
          [](AssistFetch fetch, std::string token) {
            auto body = base::DictValue().Set("receipt", token);
            // If a reply is lost, the exact same scoped receipt is safe to
            // retry. The pinned fetch also refuses a new engine or credential.
            if (!fetch.Run(kDeliveries, body.Clone())) {
              fetch.Run(kDeliveries, std::move(body));
            }
          },
          std::move(selected.fetch), *token);
    }
  }
  return AssistOutcome{std::move(*result), std::move(acknowledge_delivery)};
}

void SubmitForGeneration(PreparedAction action,
                         base::DictValue probe,
                         std::string personality,
                         std::string prompt,
                         AssistValidity still_current,
                         AssistDraftDelta emit_draft_delta,
                         AssistGenerateReply reply,
                         std::optional<base::DictValue> pixels) {
  if (!still_current.Run()) {
    std::move(reply).Run(std::nullopt);
    return;
  }
  auto worker_check = still_current;
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
      base::BindOnce(&Execute, std::move(action), std::move(probe),
                     std::move(personality), std::move(prompt),
                     std::move(pixels), std::move(worker_check),
                     std::move(emit_draft_delta)),
      base::BindOnce(
          [](AssistValidity current, AssistGenerateReply reply,
             std::optional<AssistOutcome> result) {
            std::move(reply).Run(current.Run() ? std::move(result)
                                               : std::nullopt);
          },
          std::move(still_current), std::move(reply)));
}

}  // namespace

bool AdmitAssistMenuProbe(
    std::string_view token,
    base::FunctionRef<bool(base::DictValue, base::DictValue, base::OnceClosure)>
        admit) {
  return menus::AdmitContextualAssistMenuProbe(
      ProfileManager::GetLastUsedProfileIfLoaded(), token, admit);
}

std::optional<base::ListValue> FetchAssistActionCatalog() {
  const std::optional<GURL> url = AssistEngineOrigin();
  if (!url) {
    return std::nullopt;
  }
  auto origin = credential::ParseApiOrigin(url->spec());
  auto tag = origin ? ReadTag(*url) : std::nullopt;
  auto bearer = origin ? ReadBearer(*origin) : std::nullopt;
  if (!origin || !tag || !bearer) {
    if (bearer) {
      std::ranges::fill(base::span(*bearer), '\0');
    }
    return std::nullopt;
  }
  credential::OutboundHttp request;
  request.url = url::Origin::Create(*url).Serialize() + kCatalog;
  request.method = "GET";
  request.headers.emplace_back("authorization", "Bearer " + *bearer);
  std::ranges::fill(base::span(*bearer), '\0');
  auto transport = credential::CreateUrlSessionTransportForBudget(
      base::Milliseconds(1500));
  auto response = transport->Send(request);
  std::ranges::fill(base::span(request.headers.front().second), '\0');
  if (!response || response->status < 200 || response->status >= 300 ||
      AssistEngineOrigin() != url || ReadTag(*url) != tag) {
    return std::nullopt;
  }
  auto parsed =
      base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
  const auto* states = parsed ? parsed->FindList("states") : nullptr;
  if (!states || states->empty()) {
    return std::nullopt;
  }
  return states->Clone();
}

std::optional<base::DictValue> FetchAssistPersonalities(AssistValidity current) {
  auto connection = ConnectToEngineWithFence(std::move(current));
  auto response = connection.fetch
                      ? connection.fetch.Run(kSkills, std::nullopt)
                      : std::nullopt;
  const auto* skills = response ? response->FindList("skills") : nullptr;
  if (!skills) {
    return std::nullopt;
  }
  base::ListValue options;
  for (const auto& skill : *skills) {
    const auto* entry = skill.GetIfDict();
    const auto* name = entry ? entry->FindString("name") : nullptr;
    const auto* kind = entry ? entry->FindString("kind") : nullptr;
    if (!name || name->empty() || name->size() > kMaxPersonalityBytes || !kind ||
        *kind != "personality-mode") {
      continue;
    }
    options.Append(base::DictValue().Set("name", *name).Set("kind", *kind));
    if (options.size() == kMaxPersonalities) {
      break;
    }
  }
  return base::DictValue().Set("skills", std::move(options));
}

std::optional<base::DictValue> SaveAssistSelection(
    base::DictValue selection,
    AssistValidity current) {
  const auto* text = selection.FindString("text");
  const auto* capture_id = selection.FindString("capture_id");
  if (!text || text->size() > kMaxFrameBytes ||
      base::TrimWhitespaceASCII(*text, base::TRIM_ALL).empty() ||
      !capture_id || !base::Uuid::ParseLowercase(*capture_id).is_valid()) {
    return std::nullopt;
  }
  // Construct a fresh request. The panel cannot supply a workspace, provider,
  // destination path or network URL.
  auto capture =
      base::DictValue().Set("text", *text).Set("capture_id", *capture_id);
  for (const char* key : {"source_app", "source_title", "source_url"}) {
    const auto* value = selection.FindString(key);
    if (value && value->size() <= kMaxAssistMetadataBytes) {
      capture.Set(key, *value);
    }
  }
  auto connection = ConnectToEngineWithFence(std::move(current));
  auto response = connection.fetch
                      ? connection.fetch.Run(kCaptureSelection,
                                             std::move(capture))
                      : std::nullopt;
  if (!response) {
    return std::nullopt;
  }
  const auto* path = response->FindString("path");
  if (!path || path->empty() || path->size() > kMaxAssistMetadataBytes) {
    return std::nullopt;
  }
  auto result = base::DictValue().Set("path", *path);
  const auto* confirmed_id = response->FindString("capture_id");
  const auto* excerpt_id = response->FindString("drop_id");
  if (confirmed_id && *confirmed_id == *capture_id && excerpt_id &&
      *excerpt_id == "excerpt:" + *capture_id) {
    result.Set("drop_id", *excerpt_id);
  }
  return result;
}

void NotifyBrowserAssistExcerptSaved(const base::DictValue& probe,
                                     const std::string& excerpt_id) {
  if (auto target = CaptureTarget(probe)) {
    menus::NotifyContextualAssistExcerptSaved(
        ProfileManager::GetLastUsedProfileIfLoaded(), *target, excerpt_id);
  }
}

void RunBrowserAssistGenerate(base::DictValue probe,
                              std::string action_id,
                              std::string personality,
                              std::string prompt,
                              AssistValidity still_current,
                              AssistDraftDelta emit_draft_delta,
                              AssistGenerateReply reply) {
  auto* profile = ProfileManager::GetLastUsedProfileIfLoaded();
  if (!profile) {
    std::move(reply).Run(std::nullopt);
    return;
  }
  const auto* state = probe.FindString("state");
  if (action_id == "open_hud") {
    const auto target = CaptureTarget(probe);
    if (!probe.empty() &&
        (!state || *state == "secure" || *state == "admission-failed" ||
         !target ||
         !menus::HasCurrentContextualAssistProbe(profile, *target))) {
      std::move(reply).Run(std::nullopt);
      return;
    }
    // This action only summons the signed Composer. It does not pass prompt,
    // selection, page metadata or image data to the panel or to generation.
    auto current = base::BindRepeating(
        [](const AssistValidity& presentation, base::WeakPtr<Profile> owner,
           const std::optional<ContextualAssistCaptureTarget>& target) {
          return presentation.Run() && owner &&
                 (!target ||
                  menus::HasCurrentContextualAssistProbe(owner.get(), *target));
        },
        std::move(still_current), profile->GetWeakPtr(), target);
    OpenAssistComposer(profile->GetPath(), std::move(current),
                       base::BindOnce(
                           [](AssistGenerateReply reply, bool opened) {
                             if (!opened) {
                               std::move(reply).Run(std::nullopt);
                               return;
                             }
                             std::move(reply).Run(AssistOutcome{
                                 base::DictValue()
                                     .Set("status", "composer_opened")
                                     .Set("message", "Composer opened."),
                                 {}});
                           },
                           std::move(reply)));
    return;
  }
  if (action_id == kAssistRetryAction) {
    auto target = CaptureTarget(probe);
    auto editable = probe.FindBool("retryEditable");
    const auto* original_action = probe.FindString("retryAction");
    if (!target || !state || *state != "admission-failed" || !editable ||
        !original_action || !prompt.empty()) {
      std::move(reply).Run(std::nullopt);
      return;
    }
    std::string retained_action = *original_action;
    menus::RetryContextualAssistMenuProbe(
        profile, *target, *editable, std::move(still_current),
        base::BindOnce(
            [](base::DictValue probe, std::string retained_action,
               AssistGenerateReply reply,
               std::optional<base::DictValue> refreshed,
               AssistValidity authorize) {
              const auto* state =
                  refreshed ? refreshed->FindString("state") : nullptr;
              if (!state || !authorize || !authorize.Run()) {
                std::move(reply).Run(std::nullopt);
                return;
              }
              base::DictValue target;
              target.Set("state", *state);
              if (const auto* text = refreshed->FindString("contextText")) {
                target.Set("context_text", *text);
                probe.Set("contextText", *text);
              }
              if (*state != "secure" && !retained_action.empty()) {
                target.Set("action_id", std::move(retained_action));
              }
              if (*state != "secure") {
                for (const auto& [from, to] :
                     {std::pair{"tabTitle", "window_title"},
                      std::pair{"tabUrl", "url"},
                      std::pair{"frameUrl", "frame_url"}}) {
                  if (const auto* value = probe.FindString(from)) {
                    target.Set(to, *value);
                  }
                }
                target.Set("app", "Magican");
              }
              probe.Set("state", *state);
              probe.Remove("retryAction");
              probe.Remove("retryEditable");
              std::move(reply).Run(AssistOutcome{
                  base::DictValue().Set("retry_target", std::move(target)),
                  {},
                  std::move(probe),
                  std::move(authorize)});
            },
            std::move(probe), std::move(retained_action), std::move(reply)));
    return;
  }
  if (!state || *state == "admission-failed" || *state == "secure") {
    std::move(reply).Run(std::nullopt);
    return;
  }
  AssistGenerateServices services{
      base::BindOnce(&ConnectToEngine),
      base::BindOnce(
          [](base::WeakPtr<Profile> profile,
             const ContextualAssistCaptureTarget& target) {
            return profile && menus::HasCurrentContextualAssistProbe(
                                  profile.get(), target);
          },
          profile->GetWeakPtr()),
      base::BindOnce(
          [](base::WeakPtr<Profile> profile,
             ContextualAssistCaptureTarget target, AssistReply reply) {
            menus::CaptureContextualAssistTab(
                profile.get(), std::move(target),
                base::BindOnce(
                    [](AssistReply reply, menus::ControlResult capture) {
                      std::move(reply).Run(
                          capture &&
                                  capture->FindBool("captured").value_or(false)
                              ? std::optional<base::DictValue>(
                                    std::move(*capture))
                              : std::nullopt);
                    },
                    std::move(reply)));
          },
          profile->GetWeakPtr())};
  RunAssistGenerate(std::move(services), std::move(probe), std::move(action_id),
                    std::move(personality), std::move(prompt),
                    std::move(still_current), std::move(emit_draft_delta),
                    std::move(reply));
}

void RunAssistGenerate(AssistGenerateServices services,
                       base::DictValue probe,
                       std::string action_id,
                       std::string personality,
                       std::string prompt,
                       AssistValidity still_current,
                       AssistDraftDelta emit_draft_delta,
                       AssistGenerateReply reply) {
  services.emit_draft_delta = std::move(emit_draft_delta);
  auto target = CaptureTarget(probe);
  const auto* state = probe.FindString("state");
  if (!target || !state || !still_current.Run()) {
    std::move(reply).Run(std::nullopt);
    return;
  }
  auto select = base::BindOnce(&SelectAction, std::move(services.connect),
                               *state, std::move(action_id));
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
      std::move(select),
      base::BindOnce(
          [](AssistGenerateServices services,
             ContextualAssistCaptureTarget target, base::DictValue probe,
             std::string personality, std::string prompt,
             AssistValidity current, AssistGenerateReply reply,
             std::optional<PreparedAction> prepared) {
            if (!prepared || !current.Run() ||
                !std::move(services.is_current).Run(target)) {
              std::move(reply).Run(std::nullopt);
              return;
            }
            const bool capture =
                prepared->action.FindBool("requiresScreenshot").value_or(false);
            auto submit = base::BindOnce(
                &SubmitForGeneration, std::move(*prepared), std::move(probe),
                std::move(personality), std::move(prompt), std::move(current),
                std::move(services.emit_draft_delta), std::move(reply));
            if (!capture) {
              std::move(submit).Run(std::nullopt);
              return;
            }
            std::move(services.capture)
                .Run(std::move(target), std::move(submit));
          },
          std::move(services), std::move(*target), std::move(probe),
          std::move(personality), std::move(prompt), std::move(still_current),
          std::move(reply)));
}

}  // namespace magican::helpers
