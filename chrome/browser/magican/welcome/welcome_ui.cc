// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/helpers/helper_permissions.h"
#include "chrome/browser/magican/os/url_handler_mac.h"
#include "chrome/browser/magican/runtime/runtime_lifecycle_service.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/settings_ui/cua_driver_setup.h"
#include "chrome/browser/magican/theme/magican_theme_document.h"
#include "chrome/browser/magican/welcome/welcome_constants.h"
#include "chrome/browser/magican/welcome/welcome_first_drop.h"
#include "chrome/browser/magican/welcome/welcome_resources.h"
#include "chrome/browser/magican/welcome/welcome_speech_mac.h"
#include "chrome/browser/magican/welcome/welcome_tab_offers.h"
#include "chrome/browser/magican/welcome/welcome_window.h"
#include "chrome/browser/magican_url.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_data_source.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "content/public/common/url_constants.h"
#include "services/network/public/mojom/content_security_policy.mojom.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "url/gurl.h"

namespace magican::welcome {
namespace {

bool IsRegularProfile(content::BrowserContext* context) {
  auto* profile = context ? Profile::FromBrowserContext(context) : nullptr;
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord();
}

std::string_view Resource(std::string_view path) {
  if (path.empty()) {
    return kWelcomeHtml;
  }
  if (path == "welcome.js") {
    return kWelcomeJs;
  }
  if (path == "welcome.css") {
    return kWelcomeCss;
  }
  if (path == "welcome-bridge.js" && HasWelcomeAssets()) {
    return kWelcomeBridgeJs;
  }
  return {};
}

bool IsShortString(const base::Value* value, size_t maximum = 128) {
  return value && value->is_string() && !value->GetString().empty() &&
         value->GetString().size() <= maximum;
}

bool IsOneOf(const base::Value* value,
             std::initializer_list<std::string_view> choices) {
  if (!value || !value->is_string()) {
    return false;
  }
  for (std::string_view choice : choices) {
    if (value->GetString() == choice) {
      return true;
    }
  }
  return false;
}

bool IsSequence(const base::Value* value) {
  if (!value) {
    return false;
  }
  if (value->is_int()) {
    return value->GetInt() >= 0;
  }
  constexpr double kMaxExactJsInteger = 9007199254740991.0;
  return value->is_double() && value->GetDouble() >= 0 &&
         value->GetDouble() <= kMaxExactJsInteger &&
         std::trunc(value->GetDouble()) == value->GetDouble();
}

// SetupWrite identifies the current setup revision. A renderer-provided ID
// carries no authority. A live adapter must get authority from the browser.
bool IsSetupIdentifier(const base::Value* value) {
  return IsShortString(value) &&
         std::ranges::all_of(value->GetString(), [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_';
         });
}

bool IsSetupWrite(const base::DictValue& args) {
  const auto* setup_id = args.Find("setup_id");
  return IsSetupIdentifier(args.Find("engine_id")) && setup_id &&
         (setup_id->is_none() || IsSetupIdentifier(setup_id)) &&
         IsSequence(args.Find("expected_revision")) &&
         IsSetupIdentifier(args.Find("idempotency_key"));
}

bool IsDecisionProviderUpdate(const base::Value* value) {
  if (!value || !value->is_dict()) {
    return false;
  }
  const auto& selection = value->GetDict();
  const auto* update_value = selection.FindDict("update");
  if (selection.size() != 2 || !IsSetupIdentifier(selection.Find("scope")) ||
      !update_value) {
    return false;
  }
  const auto& update = *update_value;
  const auto* provider = update.Find("provider");
  const auto* routing_revision = update.Find("routing_revision");
  const auto* key = update.Find("key");
  const auto* use_saved = update.Find("use_saved");
  return update.size() == 3u + !!key + !!use_saved &&
         IsSetupIdentifier(update.Find("revision")) && provider &&
         (provider->is_none() || IsSetupIdentifier(provider)) &&
         routing_revision &&
         (routing_revision->is_none() ||
          IsSetupIdentifier(routing_revision)) &&
         (!key || (IsShortString(key, 4096) && !provider->is_none())) &&
         (!use_saved || use_saved->is_bool());
}

bool IsPlan(const base::Value* value) {
  if (!value || !value->is_dict()) {
    return false;
  }
  const auto& choices = value->GetDict();
  const auto* models = choices.FindList("models");
  const auto* harnesses = choices.FindList("harnesses");
  const auto* infra = choices.Find("infra");
  const auto* reach = choices.Find("reach");
  if (choices.size() != 5u + (infra ? 1u : 0u) + (reach ? 1u : 0u) ||
      (infra && !IsOneOf(infra, {"magican", "own"})) ||
      (reach && !IsOneOf(reach, {"magican", "plus", "own", "off"})) ||
      !models || models->size() > 3 || !harnesses || harnesses->size() > 32 ||
      !IsOneOf(choices.Find("source"),
               {"credits", "local", "byok", "linked"}) ||
      !choices.FindBool("remote_embeddings").has_value() ||
      !choices.FindBool("decision_optimization").has_value()) {
    return false;
  }
  for (const auto& model : *models) {
    if (!IsOneOf(&model, {"generation", "decision", "distillation"})) {
      return false;
    }
  }
  for (const auto& harness : *harnesses) {
    if (!IsShortString(&harness, 64)) {
      return false;
    }
  }
  return true;
}

// A first Google click sends one credits plan. The account key is "acct-" plus
// the plan key, so the plan key has to leave room inside the 128-character limit.
bool IsCreditsAccountIntent(const base::DictValue& args) {
  const auto intent = args.FindBool("account_intent");
  const auto* key = args.FindString("idempotency_key");
  const auto* choices = args.FindDict("choices");
  const auto* source = choices ? choices->FindString("source") : nullptr;
  return args.size() == 6 && intent.value_or(false) && IsSetupWrite(args) &&
         IsPlan(args.Find("choices")) && source && *source == "credits" &&
         key && key->size() <= 123;
}

bool PlanAdmitsAccount(const base::DictValue& result,
                       std::string_view engine_id) {
  if (!result.FindBool("ok").value_or(false)) {
    return false;
  }
  const auto* value = result.FindDict("value");
  const auto* replied_engine = value ? value->FindString("engine_id") : nullptr;
  if (!value || !replied_engine || *replied_engine != engine_id ||
      !IsSetupIdentifier(value->Find("setup_id")) ||
      !IsSequence(value->Find("revision"))) {
    return false;
  }
  const auto* choices = value->FindDict("choices");
  const auto* source = choices ? choices->FindString("source") : nullptr;
  return source && *source == "credits";
}

bool IsSpeechId(const std::string* id) {
  return id && id->size() == 36 && base::Uuid::ParseLowercase(*id).is_valid();
}

bool IsRelayName(const std::string* name) {
  return name && !name->empty() && name->size() <= 63 && name->front() != '-' &&
         name->back() != '-' &&
         std::ranges::all_of(*name, [](char c) {
           return base::IsAsciiLower(c) || base::IsAsciiDigit(c) || c == '-';
         });
}

bool IsReachRequest(const base::DictValue& args) {
  const auto* setup = args.FindDict("setup");
  const auto* relay_name = args.Find("relay_name");
  return args.size() == (relay_name ? 3u : 2u) &&
         args.FindBool("accept_certificate_terms") == true &&
         setup && setup->size() == 3 &&
         IsSetupIdentifier(setup->Find("engine_id")) &&
         IsSetupIdentifier(setup->Find("setup_id")) &&
         IsSequence(setup->Find("expected_revision")) &&
         (!relay_name ||
          (relay_name->is_string() && IsRelayName(&relay_name->GetString())));
}

bool IsValidRequest(std::string_view operation, const base::DictValue& args) {
  if (first_drop::IsOperation(operation)) {
    return first_drop::IsValidRequest(operation, args);
  }
  if (operation == "enableReach") {
    return IsReachRequest(args);
  }
  if (operation == "readRegistrarZone") {
    const auto* token = args.FindString("token");
    const auto* domain = args.FindString("zone_name");
    return args.size() == 2 && token && token->size() >= 16 &&
           token->size() <= 512 &&
           std::ranges::all_of(*token, [](char c) {
             return base::IsAsciiAlpha(c) || base::IsAsciiDigit(c) ||
                    c == '_' || c == '-' || c == '.';
           }) &&
           domain && domain->size() <= 253 &&
           domain->find('.') != std::string::npos &&
           std::ranges::all_of(*domain, [](char c) {
             return base::IsAsciiLower(c) || base::IsAsciiDigit(c) ||
                    c == '-' || c == '.';
           });
  }
  if (operation == "speechAttach" || operation == "speechDetach" ||
      operation == "speechStart") {
    return args.size() == 1 && IsSpeechId(args.FindString("targetId"));
  }
  if (operation == "speechRelease" || operation == "speechCancel") {
    return args.size() == 2 && IsSpeechId(args.FindString("targetId")) &&
           IsSpeechId(args.FindString("captureId"));
  }
  if (operation == "getAppearance") {
    return args.empty();
  }
  if (operation == "setAppearance") {
    const auto* family = args.FindString("autoFamily");
    return args.size() == 2 && IsShortString(args.Find("theme"), 64) &&
           family && family->size() <= 64;
  }
  if (operation == "getSnapshot" || operation == "openStorageSettings") {
    return args.empty();
  }
  if (operation == "voicePreviewEnable" || operation == "voicePreviewDisable") {
    return args.size() == 1 && IsSpeechId(args.FindString("targetId"));
  }
  if (operation == "voicePreviewStop") {
    return args.size() == 2 && IsSpeechId(args.FindString("targetId")) &&
           IsSpeechId(args.FindString("requestId"));
  }
  if (operation == "voicePreviewPlay") {
    const auto* voice = args.FindString("voiceId");
    const auto* text = args.FindString("text");
    return args.size() == 4 && IsSpeechId(args.FindString("targetId")) &&
           IsSpeechId(args.FindString("requestId")) && voice &&
           voice->size() <= 200 && text &&
           IsShortString(args.Find("text"), 700) && base::IsStringUTF8(*text) &&
           text->find_first_of("\r\n") == std::string::npos &&
           text->find('\0') == std::string::npos;
  }
  if (operation == "getPermissionStatus" || operation == "restartCuaDriver") {
    return args.empty();
  }
  if (operation == "openPermissionSettings" || operation == "checkPermission") {
    return args.size() == 1 &&
           IsOneOf(args.Find("permission"), {"mic", "screen", "control", "disk"});
  }
  if (operation == "requestPermission") {
    return args.size() == 1 && IsOneOf(args.Find("permission"), {"microphone"});
  }
  if (operation == "plan" && args.contains("account_intent")) {
    return IsCreditsAccountIntent(args);
  }
  if (operation == "continueStep" && args.contains("decision_provider")) {
    return args.size() == 6 && IsSetupWrite(args) &&
           IsSetupIdentifier(args.Find("setup_id")) &&
           IsOneOf(args.Find("step_id"), {"decision"}) &&
           IsDecisionProviderUpdate(args.Find("decision_provider"));
  }
  if (args.size() != 5 || !IsSetupWrite(args)) {
    return false;
  }
  if (operation == "plan") {
    return IsPlan(args.Find("choices"));
  }
  if (!IsSetupIdentifier(args.Find("setup_id"))) {
    return false;
  }
  if (operation == "command") {
    return IsOneOf(args.Find("action"),
                   {"apply", "recheck", "pause", "resume", "retry", "cancel"});
  }
  return operation == "continueStep" &&
         IsOneOf(args.Find("step_id"),
                 {"account", "link", "provider", "embedding", "decision"});
}

base::DictValue SetupError(std::string_view code, std::string_view message) {
  return base::DictValue()
      .Set("ok", false)
      .Set("error",
           base::DictValue().Set("code", code).Set("message", message));
}

base::DictValue ReachReply(int status,
                           const base::DictValue* payload,
                           const base::DictValue& request) {
  if (status == 401 || status == 403) {
    return SetupError(status == 401 ? "unauthorized" : "forbidden",
                      "Sign in as an administrator on the selected engine.");
  }
  const auto* code = payload ? payload->Find("error") : nullptr;
  if (IsOneOf(code, {"stale_setup", "admin_password_required",
                    "relay_already_assigned", "invalid_relay_name",
                    "certificate_terms_required",
                    "remote_access_config_conflict"})) {
    return SetupError(code->GetString(), "Couldn’t finish Reach setup.");
  }
  const auto* setup = payload ? payload->FindDict("setup") : nullptr;
  if (!setup || *setup != *request.FindDict("setup")) {
    return SetupError("setup_outcome_unknown",
                      "Couldn’t confirm Reach on this setup.");
  }
  if (status == 202 && payload->FindBool("restart_required") == true) {
    const auto* address = payload->FindString("origin");
    const GURL origin(address ? *address : std::string());
    if (origin.SchemeIs("https") && origin.has_host() &&
        !origin.has_username() && !origin.has_password() &&
        !origin.has_query() && !origin.has_ref() && origin.path() == "/") {
      return base::DictValue().Set("ok", true).Set(
          "value", base::DictValue()
                       .Set("state", "staged")
                       .Set("origin", *address)
                       .Set("restart_required", true)
                       .Set("setup", setup->Clone()));
    }
  } else if (status == 409 && IsOneOf(code, {"relay_name_taken"})) {
    const auto* requested = request.FindString("relay_name");
    const auto* name = payload->FindString("relay_name");
    const auto* zone = payload->FindString("zone");
    const auto* hostname = payload->FindString("hostname");
    const auto* candidates = payload->FindList("suggestions");
    if (requested && name && *name == *requested && zone && !zone->empty() &&
        zone->size() <= 253 && hostname && *hostname == *name + "." + *zone &&
        candidates && candidates->size() <= 3) {
      const GURL url("https://" + *hostname);
      if (url.is_valid() && url.host() == *hostname && url.path() == "/") {
        base::ListValue suggestions;
        for (const auto& candidate : *candidates) {
          if (candidate.is_string() && IsRelayName(&candidate.GetString()) &&
              candidate.GetString() != *name) {
            suggestions.Append(candidate.Clone());
          }
        }
        return base::DictValue().Set("ok", true).Set(
            "value", base::DictValue()
                         .Set("state", "name_taken")
                         .Set("relay_name", *name)
                         .Set("zone", *zone)
                         .Set("hostname", *hostname)
                         .Set("suggestions", std::move(suggestions))
                         .Set("setup", setup->Clone()));
      }
    }
  }
  return SetupError("setup_outcome_unknown",
                    "Couldn’t confirm Reach on this setup.");
}

base::DictValue ReadWelcomePermissions() {
  auto states = base::DictValue().Set("mic", "idle").Set("disk", "idle");
  const auto helper = helpers::ReadHelperPermissions();
  const auto* mic = helper.FindString("microphone");
  const auto* speech = helper.FindString("speech_recognition");
  if (mic && speech && *mic == "granted" && *speech == "granted") {
    states.Set("mic", "allowed");
  } else if ((mic && *mic == "missing") || (speech && *speech == "missing")) {
    states.Set("mic", "denied");
  }
  const std::string disk = credential::ReadMacFullDiskAccess();
  if (disk == "granted" || disk == "missing") {
    states.Set("disk", disk == "granted" ? "allowed" : "denied");
  }
  return states;
}

GURL WelcomePermissionPane(std::string_view permission) {
  constexpr char kPrivacy[] =
      "x-apple.systempreferences:com.apple.preference.security?";
  if (permission == "mic") {
    return GURL(std::string(kPrivacy) + "Privacy_Microphone");
  }
  if (permission == "screen") {
    return GURL(std::string(kPrivacy) + "Privacy_ScreenCapture");
  }
  if (permission == "control") {
    return GURL(std::string(kPrivacy) + "Privacy_AppBundles");
  }
  return GURL(std::string(kPrivacy) + "Privacy_AllFiles");
}

base::DictValue FetchSetup(std::string operation,
                           base::DictValue args,
                           uint64_t route_revision) {
  const auto selected = edge::ReadSelectedSettingsEngineRoute();
  const auto origin =
      selected ? credential::ParseApiOrigin(selected->url.spec()) : std::nullopt;
  if (!origin || (origin->host != "127.0.0.1" && origin->host != "[::1]" &&
                  origin->host != "::1" && origin->host != "localhost")) {
    return SetupError("setup_target_not_admitted",
                      "Choose a local engine in browser Settings.");
  }
  if (selected->revision != route_revision) {
    return SetupError("wrong_engine", "Setup changed. Review the current plan.");
  }

  std::string path = "/api/magician/v2/server/setup";
  const bool write = operation != "getSnapshot";
  if (operation == "enableReach") {
    path += "/remote-access";
  } else if (operation == "readRegistrarZone") {
    path = "/api/magician/v2/server/reach/cloudflare/verify-token";
  } else if (operation == "plan") {
    path += "/plans";
  } else if (operation == "command") {
    path += "/" + *args.FindString("setup_id") + "/commands";
  } else if (operation == "continueStep") {
    path += "/" + *args.FindString("setup_id") + "/steps/" +
            *args.FindString("step_id") + "/continue";
  }

  base::DictValue request = base::DictValue()
                                .Set("url", selected->url.Resolve(path).spec())
                                .Set("method", write ? "POST" : "GET")
                                .Set("read_session", true);
  if (write) {
    const auto body = base::WriteJson(args);
    if (!body) {
      return SetupError("invalid_request", "Invalid setup request.");
    }
    request.Set("body", *body);
    request.Set("headers",
                base::DictValue().Set("content-type", "application/json"));
  }

  auto sessions = credential::CreateLoginKeychain();
  auto transport = credential::CreateDirectLoopbackUrlSessionTransport();
  const auto reply =
      base::JSONReader::ReadDict(credential::HandlePageBrokerFetch(
                                     request, *origin, *sessions, *transport),
                                 base::JSON_PARSE_RFC);
  const auto current = edge::ReadSelectedSettingsEngineRoute();
  if (!current || current->revision != route_revision ||
      current->url != selected->url) {
    return SetupError("wrong_engine", "Setup changed. Review the current plan.");
  }
  if (!reply || !reply->FindBool("ok").value_or(false)) {
    return SetupError("setup_outcome_unknown",
                      "Couldn’t confirm setup on the current engine.");
  }
  const int status = reply->FindInt("status").value_or(0);
  const auto* body = reply->FindString("body");
  auto payload = body && body->size() <= 64 * 1024
                     ? base::JSONReader::ReadDict(*body, base::JSON_PARSE_RFC)
                     : std::nullopt;
  if (operation == "enableReach") {
    return ReachReply(status, payload ? &*payload : nullptr, args);
  }
  if (operation == "readRegistrarZone") {
    if (status == 200 && payload && payload->FindList("zones") &&
        payload->FindList("checked_permissions")) {
      return base::DictValue().Set("ok", true).Set("value", std::move(*payload));
    }
    const std::string* code = payload ? payload->FindString("code") : nullptr;
    if (code && (*code == "cloudflare_token_rejected" ||
                 *code == "cloudflare_zone_read_required")) {
      return SetupError(*code, "Couldn’t read this domain with that token.");
    }
    return SetupError("registrar_zone_unavailable",
                      "Couldn’t read this domain from Cloudflare.");
  }
  if (status == 200 && payload &&
      IsSetupIdentifier(payload->Find("engine_id")) &&
      IsSequence(payload->Find("event_sequence")) &&
      IsSequence(payload->Find("revision"))) {
    // The selected loopback server admitted this browser's stored session
    // to its administrator-only setup route. Credit approval is independent.
    payload->Set("browser_session_verified", true);
    return base::DictValue().Set("ok", true).Set("value", std::move(*payload));
  }
  if (status == 401 || status == 403) {
    return SetupError(status == 401 ? "unauthorized" : "forbidden",
                      "Sign in as an administrator on the selected engine.");
  }
  if (args.contains("decision_provider") && payload) {
    const auto* code = payload->Find("code");
    if (IsOneOf(code, {"decision_settings_changed", "decision_provider_invalid",
                       "decision_key_invalid", "decision_key_missing",
                       "decision_key_refused", "decision_model_access",
                       "decision_provider_quota", "decision_provider_timeout",
                       "decision_local_not_ready", "decision_provider_unavailable",
                       "decision_settings_unavailable", "decision_scope_changed"})) {
      return SetupError(code->GetString(), "Couldn’t confirm the decision provider.");
    }
  }
  if (status == 400) {
    return SetupError("invalid_request",
                      "The engine refused that setup action.");
  }
  const auto* conflict = payload ? payload->FindString("error") : nullptr;
  if (status == 409 && conflict &&
      (*conflict == "stale_revision" || *conflict == "wrong_engine" ||
       *conflict == "idempotency_mismatch")) {
    return SetupError(*conflict, "Setup changed. Review the current plan.");
  }
  return SetupError("setup_outcome_unknown",
                    "Couldn’t confirm setup on the current engine.");
}

// The First Drop port uses setup's loopback engine, stored browser session
// and route fence. `std::nullopt` means no engine reply was read.
std::optional<first_drop::EngineReply> FetchFirstDrop(
    std::string path,
    std::optional<std::string> body,
    uint64_t route_revision) {
  const auto selected = edge::ReadSelectedSettingsEngineRoute();
  const auto origin =
      selected ? credential::ParseApiOrigin(selected->url.spec()) : std::nullopt;
  if (!origin ||
      (origin->host != "127.0.0.1" && origin->host != "[::1]" &&
       origin->host != "::1" && origin->host != "localhost") ||
      selected->revision != route_revision) {
    return std::nullopt;
  }
  base::DictValue request = base::DictValue()
                                .Set("url", selected->url.Resolve(path).spec())
                                .Set("method", body ? "POST" : "GET")
                                .Set("read_session", true);
  if (body) {
    request.Set("body", *body);
    request.Set("headers",
                base::DictValue().Set("content-type", "application/json"));
  }
  auto sessions = credential::CreateLoginKeychain();
  auto transport = credential::CreateDirectLoopbackUrlSessionTransport();
  const auto reply =
      base::JSONReader::ReadDict(credential::HandlePageBrokerFetch(
                                     request, *origin, *sessions, *transport),
                                 base::JSON_PARSE_RFC);
  const auto current = edge::ReadSelectedSettingsEngineRoute();
  if (!current || current->revision != route_revision ||
      current->url != selected->url || !reply ||
      !reply->FindBool("ok").value_or(false)) {
    return std::nullopt;
  }
  const auto* text = reply->FindString("body");
  return first_drop::EngineReply(
      reply->FindInt("status").value_or(0),
      text && text->size() <= 64 * 1024
          ? base::JSONReader::ReadDict(*text, base::JSON_PARSE_RFC)
          : std::nullopt);
}

// Which First Drop reply the engine read feeds.
enum class FirstDropStep {
  kStatus,
  kSubmit,
  // The browser refused to bind a page. A status read decides whether the
  // request was already admitted before the refusal is reported.
  kRefusedSubmit,
  kOpen,
  kConnectedApps,
};

class WelcomeMessageHandler : public content::WebUIMessageHandler {
 public:
  WelcomeMessageHandler();
  ~WelcomeMessageHandler() override;

  void RegisterMessages() override {
    web_ui()->RegisterMessageCallback(
        "magicanWelcomeInvoke",
        base::BindRepeating(&WelcomeMessageHandler::Invoke,
                            base::Unretained(this)));
  }

 private:
  // The plan key that owns the click consumed for this credits sign-in.
  struct AccountIntent {
    std::string engine_id;
    std::string plan_key;
  };

  void OnJavascriptDisallowed() override {
    weak_factory_.InvalidateWeakPtrs();
    setup_read_pending_ = false;
    setup_write_pending_ = false;
    first_drop_read_pending_ = false;
    first_drop_write_pending_ = false;
    tab_offers_.Reset();
    permission_read_pending_ = false;
    permission_document_->data.store(false);
    permission_document_ =
        base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);
    appearance_observation_.reset();
    speech_.reset();
  }

  void NotifyAppearance() {
    if (!IsJavascriptAllowed()) {
      return;
    }
    auto* contents = web_ui()->GetWebContents();
    auto* frame = web_ui()->GetRenderFrameHost();
    if (!contents || !frame || frame != contents->GetPrimaryMainFrame() ||
        !frame->IsActive() || !IsPackagedWelcomeWindow(*contents) ||
        !IsRegularProfile(contents->GetBrowserContext())) {
      return;
    }
    const GURL& url = frame->GetLastCommittedURL();
    if (url == GURL(kWelcomeUrl) || url == GURL(kWelcomeImportResumeUrl)) {
      FireWebUIListener(
          "magican-welcome-appearance",
          theme::ProfileAppearanceValue(
              *Profile::FromBrowserContext(contents->GetBrowserContext())));
    }
  }

  void EmitSpeech(base::DictValue event) {
    if (IsJavascriptAllowed()) {
      FireWebUIListener("magican-welcome-speech-event", event);
    }
  }

  WelcomeSpeech& EnsureSpeech(content::WebContents& contents) {
    if (!speech_) {
      speech_ = std::make_unique<WelcomeSpeech>(
          &contents, base::BindRepeating(&WelcomeMessageHandler::EmitSpeech,
                                         base::Unretained(this)));
    }
    return *speech_;
  }

  void ReplyError(const base::Value& callback_id,
                  std::string_view code,
                  std::string_view message) {
    ResolveJavascriptCallback(
        callback_id,
        base::DictValue()
            .Set("ok", false)
            .Set("error",
                 base::DictValue().Set("code", code).Set("message", message)));
  }

  void Invoke(const base::ListValue& values) {
    auto* contents = web_ui()->GetWebContents();
    auto* frame = web_ui()->GetRenderFrameHost();
    if (!contents || !frame || frame != contents->GetPrimaryMainFrame() ||
        frame->GetWebUI() != web_ui() || !frame->IsActive() ||
        !IsRegularProfile(contents->GetBrowserContext()) || values.empty() ||
        !IsShortString(&values[0])) {
      return;
    }
    const GURL& url = frame->GetLastCommittedURL();
    if (url != GURL(kWelcomeUrl) && url != GURL(kWelcomeImportResumeUrl)) {
      return;
    }

    AllowJavascript();
    if (!IsPackagedWelcomeWindow(*contents)) {
      ReplyError(values[0], "wrong_surface",
                 "Open Welcome from browser Settings to use native setup.");
      return;
    }
    if (values.size() != 3 || !IsShortString(&values[1], 32) ||
        !values[2].is_dict() ||
        !IsValidRequest(values[1].GetString(), values[2].GetDict())) {
      ReplyError(values[0], "invalid_request", "Invalid Welcome request.");
      return;
    }

    const std::string& operation = values[1].GetString();
    if (operation.starts_with("speech")) {
      HandleSpeech(values[0], operation, values[2].GetDict(), *frame,
                   *contents);
      return;
    }
    if (operation.starts_with("voicePreview")) {
      HandleVoicePreview(values[0], operation, values[2].GetDict(), *frame,
                         *contents);
      return;
    }
    auto* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
    if (first_drop::IsOperation(operation)) {
      HandleFirstDrop(values[0], operation, values[2].GetDict(), *frame,
                      *profile);
      return;
    }
    if (operation == "openPermissionSettings") {
      if (!frame->ConsumeTransientUserActivation()) {
        ReplyError(values[0], "interaction_required",
                   "Select that action in Welcome to continue.");
        return;
      }
      const auto& permission = *values[2].GetDict().FindString("permission");
      if (!os::BrowserUrlHandler().Open(WelcomePermissionPane(permission))) {
        ReplyError(values[0], "permission_settings_unavailable",
                   "System Settings did not open. Open it from the Dock and "
                   "choose the requested permission.");
        return;
      }
      ResolveJavascriptCallback(values[0], base::DictValue().Set("ok", true));
      return;
    }
    const bool restart_driver = operation == "restartCuaDriver";
    if (operation == "getPermissionStatus" || operation == "checkPermission" ||
        restart_driver) {
      std::string permission;
      if (operation == "checkPermission" || restart_driver) {
        if (!frame->ConsumeTransientUserActivation()) {
          ReplyError(values[0], "interaction_required",
                     "Select that action in Welcome to continue.");
          return;
        }
        permission = restart_driver
                         ? "screen"
                         : *values[2].GetDict().FindString("permission");
        if (permission == "control") {
          ReplyError(values[0], "permission_check_unavailable",
                     "Open the permission checklist to verify this grant.");
          return;
        }
      }
      if (permission_read_pending_) {
        ReplyError(values[0], "permission_check_busy",
                   "Wait for the current permission check.");
        return;
      }
      base::OnceCallback<base::DictValue()> read =
          base::BindOnce(&ReadWelcomePermissions);
      if (permission == "screen") {
        auto owner = startup::MakeCustodyOwner(profile->GetPath());
        auto ticket = startup::ObserveCustody(owner);
        ticket.document = permission_document_;
        read = base::BindOnce(
            [](startup::CustodyOwner owner, startup::CustodyTicket ticket,
               bool restart) {
              const auto permissions =
                  settings_ui::CheckPackagedCuaDriverPermissions(
                      owner, ticket, restart);
              base::DictValue states;
              if (permissions) {
                states.Set("screen",
                           permissions->screen_recording ? "allowed" : "guide");
              }
              return states;
            },
            std::move(owner), std::move(ticket), restart_driver);
      }
      permission_read_pending_ = true;
      if (!base::ThreadPool::PostTaskAndReplyWithResult(
              FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
              std::move(read),
              base::BindOnce(&WelcomeMessageHandler::FinishPermissionRead,
                             weak_factory_.GetWeakPtr(),
                             frame->GetWeakDocumentPtr(), values[0].Clone(),
                             std::move(permission)))) {
        permission_read_pending_ = false;
        ReplyError(values[0], "permission_check_unavailable",
                   "Permission status could not be checked. Open System "
                   "Settings to review it, then check again.");
      }
      return;
    }
    if (operation == "getAppearance") {
      if (!appearance_observation_) {
        appearance_observation_ =
            std::make_unique<theme::ProfileAppearanceObservation>(
                *profile,
                base::BindRepeating(&WelcomeMessageHandler::NotifyAppearance,
                                    base::Unretained(this)));
      }
      ResolveJavascriptCallback(
          values[0],
          base::DictValue()
              .Set("ok", true)
              .Set("value", theme::ProfileAppearanceValue(*profile)));
      return;
    }
    if (operation == "setAppearance") {
      const auto& args = values[2].GetDict();
      if (!frame->ConsumeTransientUserActivation() ||
          !theme::SaveAppearance(*profile, *args.FindString("theme"),
                                 *args.FindString("autoFamily"))) {
        ReplyError(values[0], "appearance_unavailable",
                   "Browser appearance was not saved. Choose the appearance "
                   "again and select Save.");
        return;
      }
      ResolveJavascriptCallback(
          values[0],
          base::DictValue()
              .Set("ok", true)
              .Set("value", theme::ProfileAppearanceValue(*profile)));
      return;
    }
    if (operation == "openStorageSettings") {
      if (!frame->ConsumeTransientUserActivation()) {
        ReplyError(values[0], "interaction_required",
                   "Select that action in Welcome to continue.");
        return;
      }
      if (!os::BrowserUrlHandler().Open(
              GURL("x-apple.systempreferences:com.apple.settings.Storage"))) {
        ReplyError(values[0], "storage_settings_unavailable",
                   "Storage settings did not open. Open System Settings and "
                   "review Storage.");
        return;
      }
      ResolveJavascriptCallback(values[0],
                                base::DictValue().Set("ok", true));
      return;
    }
    base::DictValue request_args = values[2].GetDict().Clone();
    std::optional<AccountIntent> account_intent;
    if (operation == "plan" &&
        request_args.FindBool("account_intent").value_or(false)) {
      // The plan can outlive the five-second activation. Take the gesture now
      // and carry this one account check after the plan, without a second click.
      AccountIntent intent{*request_args.FindString("engine_id"),
                           *request_args.FindString("idempotency_key")};
      request_args.Remove("account_intent");
      if (!frame->ConsumeTransientUserActivation()) {
        ReplyError(values[0], "interaction_required",
                   "Select that action in Welcome to continue.");
        return;
      }
      account_intent = std::move(intent);
    }
    if ((operation == "requestPermission" || operation == "continueStep" ||
         operation == "command" || operation == "enableReach" ||
         operation == "readRegistrarZone") &&
        !frame->ConsumeTransientUserActivation()) {
      ReplyError(values[0], "interaction_required",
                 "Select that action in Welcome to continue.");
      return;
    }
    if (operation == "requestPermission") {
      ReplyError(values[0], "setup_api_unavailable",
                 "Use the device’s settings to continue.");
      return;
    }
    const bool write = operation != "getSnapshot";
    bool& pending = write ? setup_write_pending_ : setup_read_pending_;
    if (pending) {
      ReplyError(values[0], "setup_busy",
                 "Wait for the current setup request.");
      return;
    }
    const auto* step = request_args.FindString("step_id");
    const bool open_credit_approval =
        operation == "continueStep" && step && *step == "account";
    const uint64_t route_revision = settings::EngineRouteRevision();
    pending = true;
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&FetchSetup, operation, std::move(request_args),
                       route_revision),
        base::BindOnce(&WelcomeMessageHandler::FinishSetup,
                       weak_factory_.GetWeakPtr(), frame->GetWeakDocumentPtr(),
                       values[0].Clone(), write, open_credit_approval,
                       std::move(account_intent), route_revision));
  }

  void FinishPermissionRead(content::WeakDocumentPtr document,
                            base::Value callback_id,
                            std::string permission,
                            base::DictValue states) {
    permission_read_pending_ = false;
    auto* frame = document.AsRenderFrameHostIfValid();
    auto* contents = web_ui()->GetWebContents();
    if (!IsJavascriptAllowed() || !frame || !contents ||
        frame != contents->GetPrimaryMainFrame() || !frame->IsActive() ||
        !IsPackagedWelcomeWindow(*contents) ||
        !IsRegularProfile(contents->GetBrowserContext())) {
      return;
    }
    const GURL& url = frame->GetLastCommittedURL();
    if (url != GURL(kWelcomeUrl) && url != GURL(kWelcomeImportResumeUrl)) {
      return;
    }
    if (permission.empty()) {
      ResolveJavascriptCallback(
          callback_id,
          base::DictValue().Set("ok", true).Set("value", std::move(states)));
      return;
    }
    const auto* state = states.FindString(permission);
    if (!state || *state == "idle") {
      ReplyError(callback_id, "permission_check_unavailable",
                 "This permission could not be verified. Open System Settings "
                 "to review it, then check again.");
      return;
    }
    ResolveJavascriptCallback(
        callback_id, base::DictValue().Set("ok", true).Set("value", *state));
  }

  void FinishSetup(content::WeakDocumentPtr document,
                   base::Value callback_id,
                   bool write,
                   bool open_credit_approval,
                   std::optional<AccountIntent> account_intent,
                   uint64_t route_revision,
                   base::DictValue result) {
    auto* frame = document.AsRenderFrameHostIfValid();
    auto* contents = web_ui()->GetWebContents();
    const bool welcome_document =
        IsJavascriptAllowed() && frame && contents &&
        frame == contents->GetPrimaryMainFrame() && frame->IsActive() &&
        IsPackagedWelcomeWindow(*contents) &&
        IsRegularProfile(contents->GetBrowserContext());
    const bool welcome_url =
        welcome_document &&
        (frame->GetLastCommittedURL() == GURL(kWelcomeUrl) ||
         frame->GetLastCommittedURL() == GURL(kWelcomeImportResumeUrl));
    if (settings::EngineRouteRevision() != route_revision) {
      result = SetupError("wrong_engine", "Setup changed. Review the current plan.");
    }
    if (welcome_url && account_intent &&
        PlanAdmitsAccount(result, account_intent->engine_id)) {
      const auto& value = *result.FindDict("value");
      base::DictValue account;
      account.Set("engine_id", account_intent->engine_id);
      account.Set("setup_id", *value.FindString("setup_id"));
      account.Set("expected_revision", value.Find("revision")->Clone());
      account.Set("idempotency_key", "acct-" + account_intent->plan_key);
      account.Set("step_id", "account");
      // Stay pending so a second click cannot start another write. Google
      // opens only from the account result, after the same document checks.
      base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&FetchSetup, std::string("continueStep"),
                         std::move(account), route_revision),
          base::BindOnce(&WelcomeMessageHandler::FinishSetup,
                         weak_factory_.GetWeakPtr(), std::move(document),
                         std::move(callback_id), write, true,
                         std::optional<AccountIntent>(), route_revision));
      return;
    }
    (write ? setup_write_pending_ : setup_read_pending_) = false;
    if (!welcome_document) {
      return;
    }
    if (welcome_url) {
      if (open_credit_approval && result.FindBool("ok").value_or(false)) {
        const auto* value = result.FindDict("value");
        const auto* approval = value ? value->FindDict("credit_approval") : nullptr;
        const auto* link = approval ? approval->FindString("authorization_url") : nullptr;
        GURL sign_in(link ? *link : std::string());
        if (sign_in.SchemeIs("https") && sign_in.host() == "accounts.google.com" &&
            !sign_in.has_username() && !sign_in.has_password() &&
            !sign_in.has_port() && !sign_in.has_ref() &&
            sign_in.path() == "/o/oauth2/v2/auth") {
          NavigateParams params(Profile::FromBrowserContext(contents->GetBrowserContext()),
                                std::move(sign_in), ui::PAGE_TRANSITION_LINK);
          params.disposition = WindowOpenDisposition::kNewForegroundTab;
          params.window_action = NavigateParams::WindowAction::kShowWindow;
          params.user_gesture = true;
          Navigate(&params);
        }
      }
      if (auto* value = result.FindDict("value");
          value && value->FindBool("credit_restart_required").value_or(false)) {
        if (credit_restart_route_ != route_revision ||
            (open_credit_approval && credit_restart_failed_)) {
          credit_restart_route_ = route_revision;
          credit_restart_failed_ = false;
          using Service = runtime::RuntimeLifecycleService;
          Service::GetInstance().RunBackendService(
              Service::BackendServiceAction::kRestart,
              base::BindOnce(&WelcomeMessageHandler::OnCreditRestart,
                             weak_factory_.GetWeakPtr(), route_revision));
        }
        if (credit_restart_failed_) {
          value->Set("credit_restart_failed", true);
        }
      }
      if (auto* value = result.FindDict("value")) {
        if (auto* approval = value->FindDict("credit_approval")) {
          approval->Remove("authorization_url");
        }
      }
      ResolveJavascriptCallback(callback_id, std::move(result));
    }
  }

  void OnCreditRestart(uint64_t route_revision,
                       runtime::RuntimeLifecycleService::Reply result) {
    if (credit_restart_route_ == route_revision &&
        settings::EngineRouteRevision() == route_revision) {
      credit_restart_failed_ = !result.result.has_value();
    }
  }

  void HandleSpeech(const base::Value& callback_id,
                    std::string_view operation,
                    const base::DictValue& args,
                    content::RenderFrameHost& frame,
                    content::WebContents& contents) {
    const auto& target = *args.FindString("targetId");
    if (operation == "speechAttach") {
      EnsureSpeech(contents).Attach(target);
    } else if (operation == "speechStart") {
      if (!frame.ConsumeTransientUserActivation()) {
        ReplyError(callback_id, "interaction_required",
                   "Select the microphone to speak.");
        return;
      }
      if (!speech_ || !speech_->Start(target)) {
        ReplyError(callback_id, "voice_unavailable",
                   "The microphone is unavailable. You can type here.");
        return;
      }
    } else if (speech_) {
      if (operation == "speechDetach") {
        speech_->Detach(target);
      } else if (operation == "speechRelease") {
        speech_->Release(target, *args.FindString("captureId"));
      } else if (operation == "speechCancel") {
        speech_->Cancel(target, *args.FindString("captureId"));
      }
    }
    ResolveJavascriptCallback(
        callback_id,
        base::DictValue().Set("ok", true).Set("value", base::Value()));
  }

  void HandleVoicePreview(const base::Value& callback_id,
                          std::string_view operation,
                          const base::DictValue& args,
                          content::RenderFrameHost& frame,
                          content::WebContents& contents) {
    const auto& target = *args.FindString("targetId");
    if (operation == "voicePreviewEnable") {
      if (!frame.ConsumeTransientUserActivation()) {
        ReplyError(callback_id, "interaction_required",
                   "Select Hear a voice to play a preview.");
        return;
      }
      if (!EnsureSpeech(contents).EnablePreview(target)) {
        ReplyError(callback_id, "voice_unavailable",
                   "Voice preview is unavailable. You can read the captions.");
        return;
      }
    } else if (operation == "voicePreviewPlay") {
      if (!speech_ ||
          !speech_->PlayPreview(target, *args.FindString("requestId"),
                                *args.FindString("text"),
                                *args.FindString("voiceId"))) {
        ReplyError(callback_id, "voice_unavailable",
                   "Voice preview is unavailable. You can read the captions.");
        return;
      }
    } else if (speech_) {
      if (operation == "voicePreviewStop") {
        speech_->StopPreview(target, *args.FindString("requestId"));
      } else if (operation == "voicePreviewDisable") {
        speech_->DisablePreview(target);
      }
    }
    ResolveJavascriptCallback(
        callback_id,
        base::DictValue().Set("ok", true).Set("value", base::Value()));
  }

  void HandleFirstDrop(const base::Value& callback_id,
                       std::string_view operation,
                       const base::DictValue& args,
                       content::RenderFrameHost& frame,
                       Profile& profile) {
    const bool submit = operation == first_drop::kSubmit;
    // Starting or opening a Drop takes a fresh click in this document.
    if ((submit || operation == first_drop::kOpen) &&
        !frame.ConsumeTransientUserActivation()) {
      ReplyError(callback_id, "interaction_required",
                 "Select that action in Welcome to continue.");
      return;
    }
    bool& pending =
        submit ? first_drop_write_pending_ : first_drop_read_pending_;
    if (pending) {
      ReplyError(callback_id, "setup_busy",
                 "Wait for the current Drop request.");
      return;
    }
    // Open re-admits the receipt through a status read for its request.
    FirstDropStep step = operation == first_drop::kOpen
                             ? FirstDropStep::kOpen
                             : FirstDropStep::kStatus;
    std::string path = first_drop::StatusPath(args);
    std::optional<std::string> body;
    std::string refusal;
    if (operation == first_drop::kConnectedApps) {
      step = FirstDropStep::kConnectedApps;
      path = first_drop::ConnectedAppsPath(args);
    } else if (submit) {
      // Page data leaves the browser only for the exact offered documents.
      auto pages =
          tab_offers_.Bind(profile, first_drop::RequestedOfferIds(args));
      if (pages.has_value()) {
        auto json = base::WriteJson(
            first_drop::SubmitBody(args, std::move(pages).value()));
        if (!json) {
          ReplyError(callback_id, "invalid_request",
                     "Invalid Welcome request.");
          return;
        }
        step = FirstDropStep::kSubmit;
        path = first_drop::SubmitPath(args);
        body = std::move(*json);
      } else {
        step = FirstDropStep::kRefusedSubmit;
        refusal = std::move(pages).error();
      }
    }
    const uint64_t route_revision = settings::EngineRouteRevision();
    pending = true;
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&FetchFirstDrop, std::move(path), std::move(body),
                       route_revision),
        base::BindOnce(&WelcomeMessageHandler::FinishFirstDrop,
                       weak_factory_.GetWeakPtr(), frame.GetWeakDocumentPtr(),
                       callback_id.Clone(), step, args.Clone(),
                       std::move(refusal), route_revision));
  }

  void FinishFirstDrop(content::WeakDocumentPtr document,
                       base::Value callback_id,
                       FirstDropStep step,
                       base::DictValue args,
                       std::string refusal,
                       uint64_t route_revision,
                       std::optional<first_drop::EngineReply> reply) {
    (step == FirstDropStep::kSubmit || step == FirstDropStep::kRefusedSubmit
         ? first_drop_write_pending_
         : first_drop_read_pending_) = false;
    auto* frame = document.AsRenderFrameHostIfValid();
    auto* contents = web_ui()->GetWebContents();
    if (!IsJavascriptAllowed() || !frame || !contents ||
        frame != contents->GetPrimaryMainFrame() || !frame->IsActive() ||
        !IsPackagedWelcomeWindow(*contents) ||
        !IsRegularProfile(contents->GetBrowserContext()) ||
        (frame->GetLastCommittedURL() != GURL(kWelcomeUrl) &&
         frame->GetLastCommittedURL() != GURL(kWelcomeImportResumeUrl))) {
      return;
    }
    if (settings::EngineRouteRevision() != route_revision) {
      reply.reset();
    }
    auto* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
    base::DictValue result;
    switch (step) {
      case FirstDropStep::kStatus:
        result = first_drop::StatusReply(reply, args);
        // Offers are read when the status is answered, so every id names a
        // tab document that is current for this reply.
        if (auto* value = result.FindDict("value")) {
          auto offers = tab_offers_.Refresh(*profile);
          if (!offers.selected.empty()) {
            value->Set("page_offer_id", offers.selected);
          }
          value->Set("tab_offers", std::move(offers.tabs));
        }
        break;
      case FirstDropStep::kSubmit:
        result = first_drop::SubmitReply(reply, args);
        break;
      case FirstDropStep::kRefusedSubmit:
        result = first_drop::RefusedSubmitReply(reply, args, refusal);
        break;
      case FirstDropStep::kConnectedApps:
        result = first_drop::ConnectedAppsReply(reply, args);
        break;
      case FirstDropStep::kOpen: {
        const auto target = first_drop::OpenTarget(reply, args);
        if (!target) {
          ReplyError(callback_id, "first_drop_open_unavailable",
                     "Couldn’t open this Drop. Try again.");
          return;
        }
        NavigateParams params(profile, chrome::PublicMagicanAppUrl(*target),
                              ui::PAGE_TRANSITION_LINK);
        params.disposition = WindowOpenDisposition::kNewForegroundTab;
        params.window_action = NavigateParams::WindowAction::kShowWindow;
        params.user_gesture = true;
        Navigate(&params);
        result = base::DictValue().Set("ok", true).Set("value", base::Value());
        break;
      }
    }
    ResolveJavascriptCallback(callback_id, std::move(result));
  }

  bool setup_read_pending_ = false;
  bool first_drop_read_pending_ = false;
  bool first_drop_write_pending_ = false;
  WelcomeTabOffers tab_offers_;
  std::optional<uint64_t> credit_restart_route_;
  bool credit_restart_failed_ = false;
  bool setup_write_pending_ = false;
  bool permission_read_pending_ = false;
  scoped_refptr<startup::CustodyLiveness> permission_document_ =
      base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);
  std::unique_ptr<WelcomeSpeech> speech_;
  std::unique_ptr<theme::ProfileAppearanceObservation> appearance_observation_;
  base::WeakPtrFactory<WelcomeMessageHandler> weak_factory_{this};
};

WelcomeMessageHandler::WelcomeMessageHandler() = default;
WelcomeMessageHandler::~WelcomeMessageHandler() {
  permission_document_->data.store(false);
}

}  // namespace

bool HasWelcomeAssets() {
  return !kWelcomeJs.empty();
}

WelcomeUI::WelcomeUI(content::WebUI* web_ui)
    : content::WebUIController(web_ui) {
  auto* context = web_ui->GetWebContents()->GetBrowserContext();
  if (!IsRegularProfile(context)) {
    return;
  }
  auto* source = content::WebUIDataSource::CreateAndAdd(context, kWelcomeHost);
  source->SetRequestFilter(
      base::BindRepeating(
          [](const std::string& path) { return !Resource(path).empty(); }),
      base::BindRepeating([](const std::string& path,
                             content::WebUIDataSource::GotDataCallback reply) {
        std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
            std::string(Resource(path))));
      }));
  // Svelte materializes compiled templates with innerHTML. Scripts are
  // embedded or come from Chromium's packaged WebUI runtime.
  source->DisableTrustedTypesCSP();
  using Directive = network::mojom::CSPDirectiveName;
  source->OverrideContentSecurityPolicy(
      Directive::ScriptSrc, "script-src 'self' chrome://resources;");
  source->OverrideContentSecurityPolicy(Directive::StyleSrc,
                                        "style-src 'self' 'unsafe-inline';");
  source->OverrideContentSecurityPolicy(Directive::ImgSrc,
                                        "img-src 'self' data:;");
  source->OverrideContentSecurityPolicy(Directive::FontSrc,
                                        "font-src 'self' data:;");
  source->OverrideContentSecurityPolicy(Directive::ConnectSrc,
                                        "connect-src 'none';");
  source->OverrideContentSecurityPolicy(Directive::FrameSrc,
                                        "frame-src 'none';");
  source->OverrideContentSecurityPolicy(Directive::FormAction,
                                        "form-action 'none';");
  source->OverrideContentSecurityPolicy(Directive::BaseURI, "base-uri 'none';");
  if (HasWelcomeAssets()) {
    web_ui->AddMessageHandler(std::make_unique<WelcomeMessageHandler>());
  }
}

WelcomeUI::~WelcomeUI() = default;

WelcomeUIConfig::WelcomeUIConfig()
    : content::DefaultWebUIConfig<WelcomeUI>(content::kChromeUIScheme,
                                             kWelcomeHost) {}

WelcomeUIConfig::~WelcomeUIConfig() = default;

bool WelcomeUIConfig::IsWebUIEnabled(content::BrowserContext* context) {
  return IsRegularProfile(context);
}

}  // namespace magican::welcome
