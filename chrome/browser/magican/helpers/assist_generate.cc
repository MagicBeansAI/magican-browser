// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/assist_generate.h"

#include <algorithm>
#include <string_view>
#include <utility>

#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/magican/credential/credential_engine_snapshot.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_policy.h"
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

struct Engine {
  GURL url;
  credential::EngineSessionTag tag;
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
  if (!blob || !*blob) {
    return std::nullopt;
  }
  auto bearer = credential::DecodeEngineSession(origin, **blob);
  std::ranges::fill(base::span(**blob), '\0');
  if (!bearer || !*bearer || (**bearer).empty()) {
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

std::optional<base::DictValue> Fetch(const Engine& engine,
                                     std::string_view path,
                                     std::optional<base::DictValue> body) {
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
    request.headers.emplace_back("x-workspace", "default");
    request.body = std::move(*json);
  }
  auto transport = credential::CreateUrlSessionTransportForAssist();
  auto response = transport->Send(request);
  std::ranges::fill(base::span(request.headers.front().second), '\0');
  if (!response || response->status < 200 || response->status >= 300 ||
      SelectedEngine() != engine.url || ReadTag(engine.url) != engine.tag) {
    return std::nullopt;
  }
  return base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
}

std::string ValueOr(const base::DictValue& from,
                    std::string_view field,
                    std::string_view fallback) {
  const auto* value = from.FindString(field);
  return std::string(value && !value->empty() ? std::string_view(*value)
                                              : fallback);
}

std::string State(const base::DictValue& probe) {
  const auto kind =
      ValueOr(probe, "assistState", ValueOr(probe, "contextKind", ""));
  if (kind == "selection" || kind == "selection-field" || kind == "draft" ||
      kind == "empty-context" || kind == "empty-no-context") {
    return kind;
  }
  return "page-context";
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

struct PreparedAction {
  Engine engine;
  base::DictValue action;
};

std::optional<PreparedAction> SelectAction(std::string state,
                                           std::string action_id) {
  const auto origin = SelectedEngine();
  auto tag = origin ? ReadTag(*origin) : std::nullopt;
  if (!tag) {
    return std::nullopt;
  }
  Engine engine{*origin, *tag};
  auto catalog = Fetch(engine, kCatalog, std::nullopt);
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
        return PreparedAction{std::move(engine), action->Clone()};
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

std::optional<base::DictValue> Execute(PreparedAction selected,
                                       base::DictValue probe,
                                       std::string personality,
                                       std::string prompt,
                                       std::optional<base::DictValue> capture,
                                       AssistValidity still_current) {
  if (!still_current.Run()) {
    return std::nullopt;
  }
  const std::string state = State(probe);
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
  auto result = Fetch(selected.engine, kActions, std::move(request));
  if (!result || !result->FindString("status")) {
    return std::nullopt;
  }
  const bool draft_ready = result->FindString("draftText") &&
                           !result->FindString("draftText")->empty();
  result->Set("message",
              draft_ready ? "Draft ready." : "Writing request accepted.");
  result->Set("action", std::move(selected.action));
  return result;
}

void SubmitForGeneration(PreparedAction action,
                         base::DictValue probe,
                         std::string personality,
                         std::string prompt,
                         AssistValidity still_current,
                         AssistReply reply,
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
                     std::move(pixels), std::move(worker_check)),
      base::BindOnce(
          [](AssistValidity current, AssistReply reply,
             std::optional<base::DictValue> result) {
            std::move(reply).Run(current.Run() ? std::move(result)
                                               : std::nullopt);
          },
          std::move(still_current), std::move(reply)));
}

}  // namespace

void ProbeAssistForPresentation(AssistReply reply) {
  menus::ProbeContextualAssist(
      ProfileManager::GetLastUsedProfileIfLoaded(),
      base::BindOnce(
          [](AssistReply reply, menus::ControlResult result) {
            if (result && result->FindBool("eligible").value_or(false) &&
                CaptureTarget(*result)) {
              std::move(reply).Run(std::move(*result));
              return;
            }
            std::move(reply).Run(std::nullopt);
          },
          std::move(reply)));
}

void RunAssistGenerate(base::DictValue probe,
                       std::string action_id,
                       std::string personality,
                       std::string prompt,
                       AssistValidity still_current,
                       AssistReply reply) {
  auto* profile = ProfileManager::GetLastUsedProfileIfLoaded();
  auto target = CaptureTarget(probe);
  if (!profile || !target || !still_current.Run()) {
    std::move(reply).Run(std::nullopt);
    return;
  }
  std::string state = State(probe);
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
      base::BindOnce(&SelectAction, std::move(state), std::move(action_id)),
      base::BindOnce(
          [](base::WeakPtr<Profile> profile,
             ContextualAssistCaptureTarget target, base::DictValue probe,
             std::string personality, std::string prompt,
             AssistValidity current, AssistReply reply,
             std::optional<PreparedAction> prepared) {
            if (!profile || !prepared || !current.Run()) {
              std::move(reply).Run(std::nullopt);
              return;
            }
            const bool capture =
                prepared->action.FindBool("requiresScreenshot").value_or(false);
            if (!capture && !menus::HasCurrentContextualAssistProbe(
                                profile.get(), target)) {
              std::move(reply).Run(std::nullopt);
              return;
            }
            auto submit = base::BindOnce(
                &SubmitForGeneration, std::move(*prepared), std::move(probe),
                std::move(personality), std::move(prompt), std::move(current),
                std::move(reply));
            if (!capture) {
              std::move(submit).Run(std::nullopt);
              return;
            }
            menus::CaptureContextualAssistTab(
                profile.get(), std::move(target),
                base::BindOnce(
                    [](decltype(submit) submit, menus::ControlResult capture) {
                      std::move(submit).Run(
                          capture &&
                                  capture->FindBool("captured").value_or(false)
                              ? std::optional<base::DictValue>(
                                    std::move(*capture))
                              : std::nullopt);
                    },
                    std::move(submit)));
          },
          profile->GetWeakPtr(), std::move(*target), std::move(probe),
          std::move(personality), std::move(prompt), std::move(still_current),
          std::move(reply)));
}

}  // namespace magican::helpers
