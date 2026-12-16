// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/ref_counted.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_util.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/bookmarks/bookmark_model_factory.h"
#include "chrome/browser/lifetime/application_lifetime.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/edge/edge_browser.h"
#include "chrome/browser/magican/edge/edge_service.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/helpers/helper_permissions.h"
#include "chrome/browser/magican/iroh/pipe_supervisor.h"
#include "chrome/browser/magican/os/url_handler_mac.h"
#include "chrome/browser/magican/runtime/runtime_lifecycle_service.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/settings_ui/cua_driver_setup.h"
#include "chrome/browser/magican/startup/startup_packaged_exchange.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/magican/sync/magican_sync_key.h"
#include "chrome/browser/magican/sync/magican_sync_passphrase.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"
#include "chrome/browser/magican/sync/magican_sync_service.h"
#include "chrome/browser/magican/theme/magican_theme_document.h"
#include "chrome/browser/magican/welcome/paired_sync_join.h"
#include "chrome/browser/magican/welcome/paired_join_journal.h"
#include "chrome/browser/magican/welcome/welcome_constants.h"
#include "chrome/browser/magican/welcome/welcome_first_drop.h"
#include "chrome/browser/magican/welcome/welcome_plan_bridge.h"
#include "chrome/browser/magican/welcome/welcome_policy.h"
#include "chrome/browser/magican/welcome/welcome_resources.h"
#include "chrome/browser/magican/welcome/welcome_speech_mac.h"
#include "chrome/browser/magican/welcome/welcome_tab_offers.h"
#include "chrome/browser/magican/welcome/welcome_window.h"
#include "chrome/browser/magican_url.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profiles_state.h"
#include "chrome/browser/sync/local_or_syncable_bookmark_sync_service_factory.h"
#include "chrome/browser/sync/magican_bookmark_join.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/common/pref_names.h"
#include "components/bookmarks/browser/bookmark_model.h"
#include "components/bookmarks/browser/bookmark_node.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "components/sync/base/pref_names.h"
#include "components/sync_bookmarks/bookmark_model_view.h"
#include "components/sync_bookmarks/bookmark_sync_service.h"
#include "content/public/browser/navigation_controller.h"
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

constexpr char kJoinApprovalPath[] = "/api/magician/v2/devices/me/join";

bool IsJoinApprovalId(std::string_view id) {
  if (!id.starts_with("desktop-join-")) {
    return false;
  }
  id.remove_prefix(std::string_view("desktop-join-").size());
  return id.size() == 64 && std::ranges::all_of(id, [](char c) {
           return base::IsAsciiDigit(c) || (c >= 'a' && c <= 'f');
         });
}

std::optional<base::DictValue> FetchJoinApproval(
    edge::EdgeSyncPipeAccess access,
    std::string request_id) {
  if (!access.lease || !access.lease->IsLive()) {
    return std::nullopt;
  }
  const auto& origin = access.lease->effective_origin();
  if (!origin.SchemeIs("http") || origin.host() != "127.0.0.1") {
    return std::nullopt;
  }
  credential::OutboundHttp outbound;
  if (request_id.empty()) {
    outbound.method = "POST";
    outbound.url = origin.Resolve(kJoinApprovalPath).spec();
  } else {
    if (!IsJoinApprovalId(request_id)) {
      return std::nullopt;
    }
    // The POST redeems an exact, committed Allow before Welcome proceeds.
    // A pending or denied request does not change the pairing.
    outbound.method = "POST";
    outbound.url =
        origin.Resolve(std::string(kJoinApprovalPath) + "/" + request_id)
            .spec();
  }
  outbound.headers = {{"Authorization", "Bearer " + access.bearer},
                      {"X-Magician-Device-Id", access.device_id}};
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
  if (!transport) {
    return std::nullopt;
  }
  auto reply = transport->Send(outbound);
  if (!reply.has_value() || !access.lease->IsLive()) {
    return std::nullopt;
  }
  if (!request_id.empty() && reply->status == 404) {
    return base::DictValue()
        .Set("request_id", request_id)
        .Set("state", "expired");
  }
  if (reply->status != 200 || reply->body.size() > 4096) {
    return std::nullopt;
  }
  auto result = base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  const auto* state = result ? result->FindString("state") : nullptr;
  if (!state) {
    return std::nullopt;
  }
  if (*state == "already_linked") {
    if (!request_id.empty() || result->Find("request_id")) {
      return std::nullopt;
    }
    return result;
  }
  const auto* id = result->FindString("request_id");
  if (!id || !IsJoinApprovalId(*id) ||
      (!request_id.empty() && *id != request_id) ||
      (*state != "pending" && *state != "allowed" && *state != "denied" &&
       *state != "expired")) {
    return std::nullopt;
  }
  return result;
}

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
  const auto* source = choices.Find("source");
  const auto* secondary = choices.Find("secondary_provider");
  if (choices.size() !=
          5u + (infra ? 1u : 0u) + (reach ? 1u : 0u) +
              (secondary ? 1u : 0u) ||
      (infra && !IsOneOf(infra, {"magican", "own"})) ||
      (reach && !IsOneOf(reach, {"magican", "plus", "own", "off"})) ||
      !models || models->size() > 3 || !harnesses || harnesses->size() > 32 ||
      !IsOneOf(source, {"credits", "local", "byok", "linked"}) ||
      (secondary && !secondary->is_none() &&
       (source->GetString() != "byok" ||
        !IsOneOf(secondary, {"openai", "anthropic", "google", "openrouter",
                             "xai", "deepseek"}))) ||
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
         args.FindBool("accept_certificate_terms") == true && setup &&
         setup->size() == 3 && IsSetupIdentifier(setup->Find("engine_id")) &&
         IsSetupIdentifier(setup->Find("setup_id")) &&
         IsSequence(setup->Find("expected_revision")) &&
         (!relay_name ||
          (relay_name->is_string() && IsRelayName(&relay_name->GetString())));
}

bool IsJoinSignInSet(const base::Value* value) {
  // The principal/set separator never comes from the page: a set id alone
  // cannot reach into another principal's mapping row.
  return IsShortString(value, 128) &&
         value->GetString().find('/') == std::string::npos;
}

// The exact JoinBinding payload the join page may send back. profileId
// carries the hub-minted shape, not an arbitrary string.
bool IsJoinBinding(const base::Value* value) {
  if (!value || !value->is_dict()) {
    return false;
  }
  const auto& binding = value->GetDict();
  const auto* profile_id = binding.FindString("profileId");
  return binding.size() == 5 && IsJoinSignInSet(binding.Find("signInSet")) &&
         profile_id && sync::IsValidSyncProfileId(*profile_id) &&
         IsShortString(binding.Find("profileLabel")) &&
         IsShortString(binding.Find("workspaceLabel")) &&
         IsOneOf(binding.Find("state"),
                 {"owner-confirmation-required", "bound"});
}

// The JoinBinding reply for `set`, or nullopt when the fetched offer does not
// bind this exact sign-in set to a valid sync profile.
std::optional<base::DictValue> JoinBindingForSet(const base::DictValue& offer,
                                                 std::string_view set) {
  const auto* binding = offer.FindDict("binding");
  const auto* binding_set =
      binding ? binding->FindString("sign_in_set") : nullptr;
  const auto* slot = offer.FindDict("profile");
  const auto* id = slot ? slot->FindString("id") : nullptr;
  const auto* label = slot ? slot->FindString("label") : nullptr;
  const auto* workspace = offer.FindString("workspace_label");
  if (!binding_set || *binding_set != set || !id ||
      !sync::IsValidSyncProfileId(*id) || !label || !workspace) {
    return std::nullopt;
  }
  return base::DictValue()
      .Set("signInSet", *binding_set)
      .Set("profileId", *id)
      .Set("profileLabel", *label)
      .Set("workspaceLabel", *workspace)
      .Set("state", slot->FindBool("confirmed").value_or(false)
                        ? "bound"
                        : "owner-confirmation-required");
}

// Whether the local profile already holds bookmarks the join picker must ask
// about. Folders alone do not count; only a non-empty bar/other/mobile tree.
// std::nullopt means the host cannot tell (the model has not loaded): the
// JoinHost contract rejects that read instead of reporting "no bookmarks".
std::optional<bool> ProfileHasBookmarks(Profile& profile) {
  if (!profile.IsRegularProfile() || profile.IsOffTheRecord()) {
    return false;
  }
  auto* service =
      LocalOrSyncableBookmarkSyncServiceFactory::GetForProfile(&profile);
  auto* model = service ? service->bookmark_model_view() : nullptr;
  if (!model || !model->loaded() || !model->bookmark_bar_node() ||
      !model->other_node() || !model->mobile_node()) {
    return std::nullopt;
  }
  return !model->bookmark_bar_node()->children().empty() ||
         !model->other_node()->children().empty() ||
         !model->mobile_node()->children().empty();
}

bool IsValidRequest(std::string_view operation, const base::DictValue& args) {
  if (first_drop::IsOperation(operation)) {
    return first_drop::IsValidRequest(operation, args);
  }
  if (plan_bridge::IsOperation(operation)) {
    return plan_bridge::IsValidRequest(operation, args);
  }
  if (operation == "enableReach") {
    return IsReachRequest(args);
  }
  if (operation == "setOwnReachOff") {
    return args.size() == 4 && IsSetupWrite(args) &&
           IsSetupIdentifier(args.Find("setup_id"));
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
  if (operation == "verifySecondaryProviderKey") {
    const auto* key = args.FindString("key");
    return args.size() == 5 &&
           IsSetupIdentifier(args.Find("engine_id")) &&
           args.Find("setup_id") &&
           (args.Find("setup_id")->is_none() ||
            IsSetupIdentifier(args.Find("setup_id"))) &&
           IsSequence(args.Find("expected_revision")) &&
           IsOneOf(args.Find("provider"),
                   {"openai", "anthropic", "google", "openrouter", "xai",
                    "deepseek"}) &&
           key && key->size() >= 8 && key->size() <= 1024 &&
           std::ranges::all_of(*key, [](unsigned char c) {
             return c > 0x20 && c < 0x7f;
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
  if (operation == "verifyPairedSyncCode") {
    return args.size() == 2 && IsShortString(args.Find("offerId"), 36) &&
           IsShortString(args.Find("code"), 128);
  }
  if (operation == "confirmPairedSyncOffer") {
    return args.size() == 1 && IsShortString(args.Find("offerId"), 36);
  }
  if (operation == "getAppearance" || operation == "findJoinEngine" ||
      operation == "readPairedSyncOffer") {
    return args.empty();
  }
  if (operation == "setAppearance") {
    const auto* family = args.FindString("autoFamily");
    return args.size() == 2 && IsShortString(args.Find("theme"), 64) &&
           family && family->size() <= 64;
  }
  if (operation == "getSnapshot" || operation == "openStorageSettings" ||
      operation == "readJoinRecovery" ||
      operation == "checkJoinApproval") {
    return args.empty();
  }
  if (operation == "readJoinSyncBinding") {
    return args.size() == 2 && IsJoinSignInSet(args.Find("set")) &&
           IsShortString(args.Find("workspaceId"), 64);
  }
  if (operation == "confirmJoinSyncBinding") {
    return args.size() == 1 && IsJoinBinding(args.Find("binding"));
  }
  if (operation == "submitJoinCode") {
    const auto* profile_id = args.FindString("profileId");
    return args.size() == 3 && IsJoinSignInSet(args.Find("set")) &&
           profile_id && sync::IsValidSyncProfileId(*profile_id) &&
           IsShortString(args.Find("code"), 128);
  }
  if (operation == "loadJoinWorkspaces") {
    return args.empty();
  }
  if (operation == "pairJoinWorkspace") {
    return args.size() == 1 && IsShortString(args.Find("workspaceId"), 64);
  }
  if (operation == "bookmarkJoinSets") {
    const auto* sets = args.FindList("sets");
    return args.size() == 1 && sets && sets->size() <= 16 &&
           std::ranges::all_of(*sets, [](const base::Value& set) {
             return IsJoinSignInSet(&set);
           });
  }
  if (operation == "bookmarkJoinChoice") {
    return args.size() == 2 && IsJoinSignInSet(args.Find("set")) &&
           IsOneOf(args.Find("choice"), {"keep", "replace"});
  }
  if (operation == "finishJoin") {
    const auto* ids = args.FindList("workspaceIds");
    const auto* modes = args.FindDict("setModes");
    return args.size() == 2 && modes && modes->size() <= 64 &&
           std::ranges::all_of(*modes, [](const auto& item) {
             const base::Value name(item.first);
             return IsJoinSignInSet(&name) && item.second.is_bool();
           }) && ids && !ids->empty() && ids->size() <= 64 &&
           std::ranges::all_of(*ids, [](const base::Value& id) {
             return IsShortString(&id, 64);
           });
  }
  if (operation == "setUpNew") {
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
  if (operation == "cancelAccountApproval") {
    return args.size() == 5 && IsSetupWrite(args) &&
           IsSetupIdentifier(args.Find("setup_id")) &&
           IsSpeechId(args.FindString("approval_attempt_id"));
  }
  if (operation == "reclaimCache") {
    return args.size() == 4 && IsSetupWrite(args) &&
           IsSetupIdentifier(args.Find("setup_id"));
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
    return GURL(std::string(kPrivacy) +
                (settings_ui::ControlPolicyHasSeparateAppGrants()
                     ? "Privacy_AppBundles"
                     : "Privacy_Accessibility"));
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
  } else if (operation == "setOwnReachOff") {
    path += "/plans/reach/off";
  } else if (operation == "readRegistrarZone") {
    path = "/api/magician/v2/server/reach/cloudflare/verify-token";
    // The dedicated, gesture-gated registrar read only needs Zone Read.
    // The page cannot select this mode on the Reach provisioning request.
    args.Set("registrar_lookup", true);
  } else if (operation == "verifySecondaryProviderKey") {
    path = "/api/magician/v2/server/setup/secondary-provider/verify-key";
  } else if (operation == "plan") {
    path += "/plans";
  } else if (plan_bridge::IsOperation(operation)) {
    path += plan_bridge::Path(operation);
  } else if (operation == "command") {
    path += "/" + *args.FindString("setup_id") + "/commands";
  } else if (operation == "cancelAccountApproval") {
    path += "/" + *args.FindString("setup_id") +
            "/credit-approval/cancel";
  } else if (operation == "reclaimCache") {
    path += "/" + *args.FindString("setup_id") + "/download-cache/reclaim";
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
  if (operation == "verifySecondaryProviderKey") {
    if (status == 200 && payload &&
        payload->FindBool("credential_verified") == true &&
        payload->FindString("provider") &&
        *payload->FindString("provider") == *args.FindString("provider")) {
      return base::DictValue().Set("ok", true).Set("value", std::move(*payload));
    }
    const auto* code = payload ? payload->Find("error") : nullptr;
    if (IsOneOf(code, {"invalid_api_key", "provider_request_refused",
                       "provider_access_denied", "insufficient_quota",
                       "provider_rate_limited", "provider_probe_busy",
                       "provider_unreachable", "stale_revision",
                       "setup_unavailable", "unauthorized", "invalid_request"})) {
      return SetupError(code->GetString(),
                        "Couldn’t verify the secondary provider key.");
    }
    return SetupError("provider_unreachable",
                      "Couldn’t verify the secondary provider key.");
  }
  if (operation == plan_bridge::kRequestPlanReset && status == 200) {
    // A staged reset changes nothing; only its confirmation reaches the page.
    auto staged = plan_bridge::AdmitResetConfirmation(
        payload ? &*payload : nullptr, args);
    return staged ? base::DictValue().Set("ok", true).Set("value",
                                                          std::move(*staged))
                  : SetupError("setup_outcome_unknown",
                               "Couldn’t confirm setup on the current engine.");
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
  if (operation == "reclaimCache" && conflict &&
      ((status == 409 && *conflict == "installer_busy") ||
       (status == 503 && *conflict == "reclaim_unavailable"))) {
    return SetupError(*conflict,
                      status == 409
                          ? "Private memory is installing. Try again when it "
                            "stops."
                          : "Couldn’t empty Magican’s download cache.");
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
  kFinishComplete,
  kFinishReconcile,
};

constexpr char kFirstDropNotesQuizText[] =
    "Quiz me on the notes in the selected tab";

class WelcomeMessageHandler : public content::WebUIMessageHandler {
 public:
  WelcomeMessageHandler();
  ~WelcomeMessageHandler() override;

  void RegisterMessages() override {
    web_ui()->RegisterMessageCallback(
        "magicanBrandUpdateCheck",
        base::BindRepeating(&WelcomeMessageHandler::BrandUpdateCheck,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "magicanBrandUpdateDone",
        base::BindRepeating(&WelcomeMessageHandler::BrandUpdateDone,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "magicanBrandLaunchRevealClaim",
        base::BindRepeating(&WelcomeMessageHandler::BrandLaunchRevealClaim,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "magicanWelcomeInvoke",
        base::BindRepeating(&WelcomeMessageHandler::Invoke,
                            base::Unretained(this)));
  }

 private:
  void BrandUpdateCheck(const base::Value::List& args) {
    if (args.size() != 1 || !IsShortString(&args[0])) return;
    auto* contents = web_ui()->GetWebContents();
    auto* frame = web_ui()->GetRenderFrameHost();
    if (!contents || !frame || frame != contents->GetPrimaryMainFrame() ||
        !frame->IsActive()) return;
    AllowJavascript();
    ResolveJavascriptCallback(args[0], base::Value(IsAdmittedBrandUpdateWindow(*contents)));
  }

  void BrandUpdateDone(const base::Value::List& args) {
    auto* contents = web_ui()->GetWebContents();
    auto* frame = web_ui()->GetRenderFrameHost();
    if (!args.empty() || !contents || !frame ||
        frame != contents->GetPrimaryMainFrame() || !frame->IsActive()) return;
    CompleteBrandUpdateWindow(*contents);
  }

  void BrandLaunchRevealClaim(const base::Value::List& args) {
    if (args.size() != 1 || !IsShortString(&args[0])) return;
    auto* contents = web_ui()->GetWebContents();
    auto* frame = web_ui()->GetRenderFrameHost();
    if (!contents || !frame || frame != contents->GetPrimaryMainFrame() ||
        !frame->IsActive() || !IsPackagedWelcomeWindow(*contents) ||
        !IsRegularProfile(contents->GetBrowserContext())) {
      return;
    }
    AllowJavascript();
    ResolveJavascriptCallback(args[0], base::Value(ClaimBrandLaunchReveal()));
  }

  // The plan key that owns the click consumed for this credits sign-in.
  struct AccountIntent {
    std::string engine_id;
    std::string plan_key;
  };

  void OnJavascriptDisallowed() override {
    weak_factory_.InvalidateWeakPtrs();
    CancelFinishIdentityRead();
    finish_document_->data.store(false);
    finish_document_ =
        base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);
    join_approval_pending_ = false;
    join_approval_request_.clear();
    join_approval_access_.reset();
    setup_read_pending_ = false;
    setup_write_pending_ = false;
    first_drop_read_pending_ = false;
    first_drop_write_pending_ = false;
    tab_offers_.Reset();
    permission_read_pending_ = false;
    join_workspaces_pending_ = false;
    join_unpaired_workspaces_.clear();
    join_roster_access_.reset();
    join_roster_revision_.reset();
    join_paired_accesses_.clear();
    if (multi_pipe_retirement_) {
      multi_pipe_retirement_->Retire();
    }
    // Retirement fences the old document's future sends. An admitted send
    // remains protected by its journal; the next document can explicitly
    // reconcile that exact attempt instead of remaining permanently busy.
    paired_offer_pending_ = false;
    multi_pipe_retirement_ = base::MakeRefCounted<PairedJoinAttempt>();
    CancelPairedBookmarkAttempt();
    paired_offer_.reset();
    paired_offer_access_.reset();
    paired_offer_revision_.reset();
    paired_offer_id_.clear();
    verified_paired_key_.reset();
    verified_join_keys_.clear();
    pending_bookmark_choices_.clear();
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

  static bool SameJoinPairing(const edge::EdgeSyncPipeAccess& original,
                              const edge::EdgeSyncPipeAccess& current) {
    return original.lease && original.lease == current.lease &&
           original.lease->IsLive() &&
           original.principal == current.principal &&
           original.engine_origin == current.engine_origin &&
           original.device_id == current.device_id &&
           original.bearer == current.bearer;
  }

  void ReplyJoinApproval(const base::Value& callback_id, base::Value reply) {
    ResolveJavascriptCallback(
        callback_id,
        base::DictValue().Set("ok", true).Set("value", std::move(reply)));
  }

  void HandleJoinApproval(const base::Value& callback_id,
                          bool begin,
                          Profile& profile,
                          content::RenderFrameHost& frame,
                          content::WebContents& contents) {
    if (frame.GetLastCommittedURL() != GURL(kWelcomeUrl) ||
        contents.GetController().GetPendingEntry()) {
      ReplyError(callback_id, "wrong_surface",
                 "Open Welcome to join this Mac.");
      return;
    }
    if (join_approval_pending_) {
      ReplyError(callback_id, "join_busy", "Wait for the current join check.");
      return;
    }
    if (begin && !frame.ConsumeTransientUserActivation()) {
      ReplyError(callback_id, "interaction_required",
                 "Select Join your Magican in Welcome.");
      return;
    }
    auto* service = edge::GetEdgeSettingsService(profile);
    auto access = service ? service->GetSyncPipeAccess() : std::nullopt;
    if (begin) {
      join_approval_request_.clear();
      join_approval_access_.reset();
      if (!access) {
        ReplyJoinApproval(callback_id,
                          base::Value(base::DictValue().Set("found", false)));
        return;
      }
    } else if (!access || !join_approval_access_ ||
               join_approval_request_.empty() ||
               !SameJoinPairing(*join_approval_access_, *access)) {
      ReplyJoinApproval(callback_id, base::Value("expired"));
      return;
    }
    join_approval_pending_ = true;
    auto fetch =
        base::BindOnce(&FetchJoinApproval, *access, join_approval_request_);
    auto reply =
        base::BindOnce(&WelcomeMessageHandler::FinishJoinApproval,
                       weak_factory_.GetWeakPtr(), frame.GetWeakDocumentPtr(),
                       callback_id.Clone(), begin, std::move(*access));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            std::move(fetch), std::move(reply))) {
      join_approval_pending_ = false;
      ReplyError(callback_id, "join_unavailable",
                 "The paired engine could not be checked.");
    }
  }

  void FinishJoinApproval(content::WeakDocumentPtr document,
                          base::Value callback_id,
                          bool begin,
                          edge::EdgeSyncPipeAccess requested,
                          std::optional<base::DictValue> reply) {
    join_approval_pending_ = false;
    auto* frame = document.AsRenderFrameHostIfValid();
    auto* contents = web_ui()->GetWebContents();
    if (!IsJavascriptAllowed() || !frame || !contents ||
        frame != contents->GetPrimaryMainFrame() || !frame->IsActive() ||
        frame->GetLastCommittedURL() != GURL(kWelcomeUrl) ||
        contents->GetController().GetPendingEntry() ||
        !IsPackagedWelcomeWindow(*contents) ||
        !IsRegularProfile(contents->GetBrowserContext())) {
      return;
    }
    auto* service = edge::GetEdgeSettingsService(
        *Profile::FromBrowserContext(contents->GetBrowserContext()));
    auto current = service ? service->GetSyncPipeAccess() : std::nullopt;
    if (!current || !SameJoinPairing(requested, *current) || !reply) {
      ReplyError(callback_id, "join_unavailable",
                 "Could not check this Mac. Check the pairing and try again.");
      return;
    }
    const auto* state = reply->FindString("state");
    const auto* id = state ? reply->FindString("request_id") : nullptr;
    if (begin) {
      auto result = base::DictValue().Set("found", false);
      if (state && *state == "already_linked") {
        result.Set("found", true).Set("alreadyLinked", true);
      } else if (id && IsJoinApprovalId(*id)) {
        join_approval_access_ = std::move(current);
        join_approval_request_ = *id;
        result.Set("found", true).Set("alreadyLinked", false);
      }
      ReplyJoinApproval(callback_id, base::Value(std::move(result)));
      return;
    }
    if (!id || *id != join_approval_request_ ||
        (*state != "pending" && *state != "allowed" && *state != "denied" &&
         *state != "expired")) {
      ReplyJoinApproval(callback_id, base::Value("expired"));
      return;
    }
    ReplyJoinApproval(callback_id, base::Value(*state));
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
    if (operation == "readPairedSyncOffer" ||
        operation == "confirmPairedSyncOffer") {
      HandlePairedSyncOffer(values[0],
                            values[2].GetDict().FindString("offerId"), *profile,
                            *frame, *contents);
      return;
    }
    if (operation == "verifyPairedSyncCode") {
      HandleVerifyPairedSyncCode(values[0], values[2].GetDict(), *profile,
                                 *frame, *contents);
      return;
    }
    if (operation == "findJoinEngine") {
      HandleJoinApproval(values[0], /*begin=*/true, *profile, *frame,
                         *contents);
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
      auto response = base::DictValue().Set("ok", true);
      if (permission == "control") {
        response.Set("value", settings_ui::ControlPolicyHasSeparateAppGrants()
                                  ? "System & App Protection Override"
                                  : "Accessibility");
      }
      ResolveJavascriptCallback(values[0], std::move(response));
      return;
    }
    const bool restart_driver = operation == "restartCuaDriver";
    if (operation == "checkJoinApproval") {
      HandleJoinApproval(values[0], /*begin=*/false, *profile, *frame,
                         *contents);
      return;
    }
    if (operation == "readJoinRecovery" || operation == "readJoinSyncBinding" ||
        operation == "confirmJoinSyncBinding" ||
        operation == "submitJoinCode" || operation == "loadJoinWorkspaces" ||
        operation == "pairJoinWorkspace" || operation == "bookmarkJoinSets" ||
        operation == "bookmarkJoinChoice" || operation == "finishJoin" ||
        operation == "setUpNew") {
      HandleJoinHost(values[0], operation, values[2].GetDict(), *profile,
                     *frame, *contents);
      return;
    }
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
        if (permission == "control" &&
            settings_ui::ControlPolicyHasSeparateAppGrants()) {
          ReplyError(values[0], "permission_check_unavailable",
                     "Check CuaDriver’s access to the apps you selected in "
                     "System Settings.");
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
      if (permission == "screen" || permission == "control") {
        auto owner = startup::MakeCustodyOwner(profile->GetPath());
        auto ticket = startup::ObserveCustody(owner);
        ticket.document = permission_document_;
        read = base::BindOnce(
            [](startup::CustodyOwner owner, startup::CustodyTicket ticket,
               std::string permission, bool restart) {
              const auto permissions =
                  settings_ui::CheckPackagedCuaDriverPermissions(
                      owner, ticket, restart);
              base::DictValue states;
              if (permissions) {
                // The legacy Control row is the signed driver's Accessibility
                // grant. On macOS with per-app control this input is refused
                // before the worker can report an unrelated Accessibility
                // grant.
                const bool allowed = permission == "control"
                                         ? permissions->accessibility
                                         : permissions->screen_recording;
                states.Set(permission, allowed ? "allowed" : "guide");
              }
              return states;
            },
            std::move(owner), std::move(ticket), permission, restart_driver);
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
         operation == "command" || operation == "cancelAccountApproval" ||
         operation == "reclaimCache" || operation == "enableReach" ||
         operation == "setOwnReachOff" ||
         operation == plan_bridge::kConfirmPlanReset ||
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

  static bool SamePairedAccess(const edge::EdgeSyncPipeAccess& a,
                               const edge::EdgeSyncPipeAccess& b) {
    return a.lease && a.lease == b.lease && a.lease->IsLive() &&
           a.owner_profile_path == b.owner_profile_path &&
           a.principal == b.principal && a.engine_origin == b.engine_origin &&
           a.workspace == b.workspace && a.device_id == b.device_id &&
           a.bearer == b.bearer;
  }

  static bool SamePairedInstallation(const edge::EdgeSyncPipeAccess& a,
                                     const edge::EdgeSyncPipeAccess& b) {
    return a.lease && b.lease && a.lease->IsLive() && b.lease->IsLive() &&
           a.owner_profile_path == b.owner_profile_path &&
           a.principal == b.principal && a.engine_origin == b.engine_origin &&
           a.lease->server_id() == b.lease->server_id();
  }

  bool IsCurrentPairedOffer(Profile& profile, std::string_view id) {
    if (!paired_offer_ || !paired_offer_access_ || paired_offer_id_ != id ||
        paired_offer_access_->owner_profile_path != profile.GetPath() ||
        !paired_offer_revision_ || !paired_offer_revision_->session ||
        *paired_offer_revision_ != edge::SelectedInstallationRevision(profile)) {
      if (multi_pipe_retirement_)
        multi_pipe_retirement_->Retire();
      return false;
    }
    const auto selected = edge::GetSelectedSyncPipeAccess(profile);
    if (!selected || *paired_offer_revision_ != edge::SelectedInstallationRevision(profile) ||
        !SamePairedInstallation(*paired_offer_access_, *selected)) {
      if (multi_pipe_retirement_)
        multi_pipe_retirement_->Retire();
      return false;
    }
    const auto live = edge::GetLiveSyncPipeAccesses();
    if (*paired_offer_revision_ != edge::SelectedInstallationRevision(profile)) {
      if (multi_pipe_retirement_)
        multi_pipe_retirement_->Retire();
      return false;
    }
    return std::ranges::any_of(live, [&](const auto& current) {
      return current.owner_profile_path == profile.GetPath() &&
             SamePairedAccess(current, *paired_offer_access_);
    });
  }

  scoped_refptr<PairedJoinAttempt> NewGuardedJoinAttempt(
      content::WeakDocumentPtr document) {
    auto attempt = base::MakeRefCounted<PairedJoinAttempt>();
    auto* owner = Profile::FromBrowserContext(web_ui()->GetWebContents()->GetBrowserContext());
    attempt->SetCommitFence(
        edge::MakeSelectedInstallationCommitFence(*owner, *paired_offer_revision_));
    attempt->SetAdmissionGuard(
        base::SequencedTaskRunner::GetCurrentDefault(),
        base::BindRepeating(
            [](base::WeakPtr<WelcomeMessageHandler> self,
               content::WeakDocumentPtr document, std::string offer_id,
               edge::EdgeSyncPipeAccess access) {
              if (!self)
                return false;
              auto* contents = self->web_ui()->GetWebContents();
              if (!self->IsPairedSyncDocument(document.AsRenderFrameHostIfValid(),
                                              contents))
                return false;
              auto* owner = Profile::FromBrowserContext(contents->GetBrowserContext());
              return self->paired_offer_access_ &&
                     SamePairedAccess(access, *self->paired_offer_access_) &&
                     self->IsCurrentPairedOffer(*owner, offer_id);
            }, weak_factory_.GetWeakPtr(), document, paired_offer_id_,
            *paired_offer_access_));
    return attempt;
  }

  bool IsPairedSyncDocument(content::RenderFrameHost* frame,
                            content::WebContents* contents) {
    return IsJavascriptAllowed() && frame && contents &&
           frame == contents->GetPrimaryMainFrame() && frame->IsActive() &&
           frame->GetLastCommittedURL() == GURL(kWelcomeUrl) &&
           !contents->GetController().GetPendingEntry() &&
           IsPackagedWelcomeWindow(*contents) &&
           IsRegularProfile(contents->GetBrowserContext());
  }

  void HandleVerifyPairedSyncCode(const base::Value& callback_id,
                                  const base::DictValue& args,
                                  Profile& profile,
                                  content::RenderFrameHost& frame,
                                  content::WebContents& contents) {
    const auto& id = *args.FindString("offerId");
    if (paired_offer_pending_ || !IsPairedSyncDocument(&frame, &contents) ||
        !IsCurrentPairedOffer(profile, id)) {
      ReplyError(callback_id, "sync_unavailable",
                 "Check the sync offer again.");
      return;
    }
    if (!frame.ConsumeTransientUserActivation()) {
      ReplyError(callback_id, "interaction_required",
                 "Select Verify in Welcome.");
      return;
    }

    DiscardVerifiedJoinKey();
    if (!JoinTargetAvailableOrCreatable(profile, *paired_offer_,
                                        *paired_offer_access_)) {
      ReplyError(
          callback_id, "wrong_sign_in_set",
          "Open this workspace on this Mac, then check the sync offer again.");
      return;
    }
    const auto key = sync::SyncKeyFromCode(*args.FindString("code"));
    if (!key) {
      ReplyError(callback_id, "wrong_code",
                 "Check the sync code and try again.");
      return;
    }
    paired_offer_pending_ = true;
    auto verify = base::BindOnce(&VerifyPairedSyncCode, *paired_offer_access_,
                                 paired_offer_->Clone(), *key);
    auto reply =
        base::BindOnce(&WelcomeMessageHandler::FinishVerifyPairedSyncCode,
                       weak_factory_.GetWeakPtr(), frame.GetWeakDocumentPtr(),
                       callback_id.Clone(), id);
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            std::move(verify), std::move(reply))) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_unavailable",
                 "The sync code could not be checked.");
    }
  }

  void FinishVerifyPairedSyncCode(content::WeakDocumentPtr document,
                                  base::Value callback_id,
                                  std::string id,
                                  VerifiedPairedSyncCode result) {
    paired_offer_pending_ = false;
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents)) {
      return;
    }
    auto* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
    if (!IsCurrentPairedOffer(*profile, id) ||
        result.state == VerifiedPairedSyncCode::State::kUnavailable) {
      ReplyError(callback_id, "sync_unavailable",
                 "The sync code could not be checked.");
      return;
    }
    if (result.state == VerifiedPairedSyncCode::State::kWrongCode) {
      ReplyError(callback_id, "wrong_code",
                 "Check the sync code and try again.");
      return;
    }
    const auto* principal = paired_offer_->FindString("principal");
    const auto* binding = paired_offer_->FindDict("binding");
    const auto* set = binding ? binding->FindString("sign_in_set") : nullptr;
    const auto* slot = paired_offer_->FindDict("profile");
    const auto* sync_id = slot ? slot->FindString("id") : nullptr;
    const auto* stamp = paired_offer_->FindString("pipe_stamp");
    if (!result.key || !principal || !set || !sync_id || !stamp ||
        !IsValidPairedPipeStamp(*stamp) ||
        !sync::IsValidSyncProfileId(*sync_id)) {
      ReplyError(callback_id, "sync_unavailable",
                 "The sync profile could not be checked.");
      return;
    }
    verified_paired_key_ = std::move(result.key);
    verified_join_keys_.insert_or_assign(
        *set, VerifiedJoinKey{paired_offer_->Clone(), *stamp, *verified_paired_key_});
    ResolveJavascriptCallback(
        callback_id, base::DictValue().Set("ok", true).Set("value", true));
  }

  // Drops the verified result for the stashed offer's sign-in set: a new
  // verification attempt or a consumed/applied key must not leave a stale
  // code result behind for that set.
  void DiscardVerifiedJoinKey() {
    if (paired_offer_) {
      if (const auto* binding = paired_offer_->FindDict("binding")) {
        if (const auto* set = binding->FindString("sign_in_set")) {
          verified_join_keys_.erase(*set);
        }
      }
    }
    verified_paired_key_.reset();
  }

  // Earlier sets keep their verified code while Welcome works through the
  // other sets. A replacement profile in the same set never gets that key.
  std::optional<sync::SyncKey> JoinVerifiedKeyForOffer(
      const base::DictValue& offer) {
    const auto* binding = offer.FindDict("binding");
    const auto* set = binding ? binding->FindString("sign_in_set") : nullptr;
    const auto* stamp = offer.FindString("pipe_stamp");
    if (!set || !stamp || !IsValidPairedPipeStamp(*stamp))
      return std::nullopt;
    const auto it = verified_join_keys_.find(*set);
    if (it == verified_join_keys_.end())
      return std::nullopt;
    if (SameConfirmedPairedOffer(it->second.offer, offer) &&
        SamePairedPipeStamp(it->second.stamp, *stamp))
      return it->second.key;
    // Workspaces in one set have distinct bindings. Reuse a verified key
    // only if the exact offer on which it was proven belongs to this plan.
    if (!SamePairedLocalSet(it->second.offer, offer) || multi_pipe_journal_.empty())
      return std::nullopt;
    const auto plan = base::JSONReader::ReadDict(multi_pipe_journal_, base::JSON_PARSE_RFC);
    const auto* rows = plan ? plan->FindList("attempts") : nullptr;
    if (!rows || std::ranges::none_of(*rows, [&](const auto& value) {
          const auto* row = value.GetIfDict();
          const auto* saved = row ? row->FindDict("offer") : nullptr;
          const auto* saved_stamp = row ? row->FindString("pipe_stamp") : nullptr;
          return saved && saved_stamp && SamePairedPipeStamp(it->second.stamp, *saved_stamp) &&
                 SameConfirmedPairedOffer(it->second.offer, *saved);
        }))
      return std::nullopt;
    return it->second.key;
  }

  // -- Join your Magican host (designs/profile.html §5) -------------------
  //
  // The page-facing ops below admit the JoinHost contract shapes and reuse
  // the paired-offer state, the verified-code check and the bookmark staging
  // machinery. A sign-in set argument must match the currently stashed offer
  // exactly: the fetched offer, not the page, carries the authority.

  void HandleJoinHost(const base::Value& callback_id,
                      std::string_view operation,
                      const base::DictValue& args,
                      Profile& profile,
                      content::RenderFrameHost& frame,
                      content::WebContents& contents) {
    if (operation == "setUpNew") {
      // The packaged page switches to the new-setup scene locally; a hosted
      // /join page leaves navigation to its own shell. Admitted only as a
      // gesture so an injected script cannot drive the scene silently.
      if (!frame.ConsumeTransientUserActivation()) {
        ReplyError(callback_id, "interaction_required",
                   "Select Set up a new Magican in Welcome.");
        return;
      }
      ResolveJavascriptCallback(
          callback_id, base::DictValue().Set("ok", true).Set("value", true));
      return;
    }
    if (operation == "readJoinRecovery") {
      HandleReadJoinRecovery(callback_id, profile, frame);
      return;
    }
    if (operation == "readJoinSyncBinding") {
      HandleReadJoinSyncBinding(callback_id, *args.FindString("set"),
                                *args.FindString("workspaceId"), profile,
                                frame, contents);
      return;
    }
    if (operation == "confirmJoinSyncBinding") {
      HandleConfirmJoinSyncBinding(callback_id, *args.FindDict("binding"),
                                   profile, frame, contents);
      return;
    }
    if (operation == "submitJoinCode") {
      HandleSubmitJoinCode(callback_id, args, profile, frame, contents);
      return;
    }
    if (operation == "loadJoinWorkspaces") {
      HandleLoadJoinWorkspaces(callback_id, profile, frame, contents);
      return;
    }
    if (operation == "pairJoinWorkspace") {
      HandlePairJoinWorkspace(callback_id, *args.FindString("workspaceId"),
                              profile, frame, contents);
      return;
    }
    if (operation == "bookmarkJoinSets") {
      HandleBookmarkJoinSets(callback_id, *args.FindList("sets"), profile,
                             frame, contents);
      return;
    }
    if (operation == "bookmarkJoinChoice") {
      HandleBookmarkJoinChoice(callback_id, args, profile, frame, contents);
      return;
    }
    HandleFinishJoin(callback_id, *args.FindList("workspaceIds"),
                     *args.FindDict("setModes"), profile,
                     frame, contents);
  }

  void HandleReadJoinRecovery(const base::Value& callback_id,
                              Profile& profile,
                              content::RenderFrameHost& frame) {
    const auto document = frame.GetWeakDocumentPtr();
    const edge::SelectedInstallationVersion selection_revision = edge::SelectedInstallationRevision(profile);
    auto access = edge::GetSelectedSyncPipeAccess(profile);
    if (!selection_revision.session || selection_revision != edge::SelectedInstallationRevision(profile) ||
        !access || access->owner_profile_path != profile.GetPath() ||
        access->principal.empty() || !access->engine_origin.is_valid() ||
        !access->lease || !access->lease->IsLive() ||
        access->lease->server_id().empty()) {
      ReplyError(callback_id, "sync_unavailable", "Check the current pairing and try again.");
      return;
    }
    auto work = base::BindOnce([](base::FilePath path, bool resume_needed,
                                  std::string principal, std::string origin,
                                  std::string server) {
      const auto saved = ReadPairedJoinJournal(path);
      base::DictValue result;
      if (saved.state == PairedJournalState::kAbsent) {
        result.Set("state", "absent");
        return result;
      }
      const auto plan = (saved.state == PairedJournalState::kPresent ||
                         saved.state == PairedJournalState::kCompleted)
          ? base::JSONReader::ReadDict(saved.record, base::JSON_PARSE_RFC)
          : std::nullopt;
      const auto* selection = plan ? plan->FindList("selected_workspaces") : nullptr;
      const auto* modes = plan ? plan->FindDict("set_modes") : nullptr;
      const auto* choices = plan ? plan->FindDict("bookmark_choices") : nullptr;
      const auto* rows = plan ? plan->FindList("attempts") : nullptr;
      const auto* primary = plan ? plan->FindDict("primary_offer") : nullptr;
      const auto* primary_workspace = primary ? primary->FindString("workspace_id") : nullptr;
      const auto* primary_binding = primary ? primary->FindDict("binding") : nullptr;
      const auto* primary_set = primary_binding ? primary_binding->FindString("sign_in_set") : nullptr;
      if (!selection || !modes || !choices || !primary_workspace || !primary_set ||
          !ValidatePairedRecoveryRows(*plan, *selection)) {
        result.Set("state", "invalid");
        return result;
      }
      if (!rows || std::ranges::any_of(*rows, [&](const auto& entry) {
            const auto* row = entry.GetIfDict();
            const auto* saved_principal = row ? row->FindString("principal") : nullptr;
            const auto* saved_origin = row ? row->FindString("origin") : nullptr;
            const auto* saved_server = row ? row->FindString("server") : nullptr;
            return !saved_principal || *saved_principal != principal ||
                   !saved_origin || *saved_origin != origin ||
                   !saved_server || *saved_server != server;
          })) {
        // An already confirmed completion is historical for another pairing;
        // an unfinished plan must remain fenced and expose no saved choices.
        result.Set("state", saved.state == PairedJournalState::kCompleted && !resume_needed
                                ? "absent" : "invalid");
        return result;
      }
      result.Set("state", "present")
          .Set("completed", saved.state == PairedJournalState::kCompleted)
          .Set("confirmed", saved.state == PairedJournalState::kCompleted && !resume_needed)
          .Set("primaryWorkspaceId", *primary_workspace)
          .Set("primarySignInSet", *primary_set)
          .Set("workspaceIds", selection->Clone())
          .Set("setModes", modes->Clone())
          .Set("bookmarkChoices", choices->Clone());
      return result;
    }, profile.GetPath(), profile.GetPrefs()->GetBoolean(sync::kResumePairedJoinPlanPref),
       access->principal, access->engine_origin.spec(), access->lease->server_id());
    auto [reply, refused] = base::SplitOnceCallback(base::BindOnce(
        [](base::WeakPtr<WelcomeMessageHandler> self, content::WeakDocumentPtr document,
           base::Value callback, edge::EdgeSyncPipeAccess captured,
           edge::SelectedInstallationVersion selection_revision, base::DictValue result) {
          if (!self || !IsPairedSyncDocument(document.AsRenderFrameHostIfValid(),
                                              self->web_ui()->GetWebContents()))
            return;
          auto* owner = Profile::FromBrowserContext(self->web_ui()->GetWebContents()->GetBrowserContext());
          auto current = owner ? edge::GetSelectedSyncPipeAccess(*owner) : std::nullopt;
          if (!current || selection_revision != edge::SelectedInstallationRevision(*owner) ||
              !SamePairedAccess(captured, *current)) {
            self->ReplyError(callback, "sync_unavailable", "The pairing changed. Try again.");
            return;
          }
          const auto* state = result.FindString("state");
          if (!state || *state == "invalid") {
            self->ReplyError(callback, "sync_outcome_unknown", "The earlier join could not be restored.");
            return;
          }
          if (*state == "absent") {
            self->ResolveJavascriptCallback(callback, base::DictValue().Set("ok", true).Set("value", base::Value()));
            return;
          }
          result.Remove("state");
          self->ResolveJavascriptCallback(callback, base::DictValue().Set("ok", true).Set("value", std::move(result)));
        }, weak_factory_.GetWeakPtr(), document, callback_id.Clone(), std::move(*access),
        selection_revision));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives(),
                        base::TaskPriority::USER_VISIBLE}, std::move(work), std::move(reply))) {
      base::DictValue invalid;
      invalid.Set("state", "invalid");
      std::move(refused).Run(std::move(invalid));
    }
  }

  void HandleReadJoinSyncBinding(const base::Value& callback_id,
                                 std::string set,
                                 const std::string& workspace,
                                 Profile& profile,
                                 content::RenderFrameHost& frame,
                                 content::WebContents& contents) {
    const edge::SelectedInstallationVersion selection_revision = edge::SelectedInstallationRevision(profile);
    if (frame.GetLastCommittedURL() != GURL(kWelcomeUrl) ||
        contents.GetController().GetPendingEntry()) {
      ReplyError(callback_id, "wrong_surface",
                 "Open Welcome to join this Mac.");
      return;
    }
    if (paired_offer_pending_) {
      ReplyError(callback_id, "sync_busy", "Wait for the current sync check.");
      return;
    }
    const auto selected = edge::GetSelectedSyncPipeAccess(profile);
    if (!selected || (join_roster_access_ &&
                      (!join_roster_revision_ ||
                       *join_roster_revision_ != edge::SelectedInstallationRevision(profile) ||
                       !SamePairedInstallation(*join_roster_access_, *selected)))) {
      if (multi_pipe_retirement_)
        multi_pipe_retirement_->Retire();
      ReplyError(callback_id, "sync_unavailable", "Reload your workspaces and try again.");
      return;
    }
    const auto roster_owner = join_roster_access_
                                  ? join_roster_access_
                                  : selected;
    std::vector<edge::EdgeSyncPipeAccess> accesses;
    for (auto& access : edge::GetLiveSyncPipeAccesses()) {
      if (access.owner_profile_path == profile.GetPath() &&
          access.workspace == workspace && roster_owner &&
          access.principal == roster_owner->principal &&
          access.engine_origin == roster_owner->engine_origin &&
          access.lease && roster_owner->lease &&
          access.lease->server_id() == roster_owner->lease->server_id())
        accesses.push_back(std::move(access));
    }
    if (!selection_revision.session || accesses.empty() || selection_revision != edge::SelectedInstallationRevision(profile)) {
      ReplyError(callback_id, "sync_unavailable", "Check the current pairing and try again.");
      return;
    }
    paired_offer_pending_ = true;
    auto fetch = base::BindOnce(
        [](std::vector<edge::EdgeSyncPipeAccess> pipes, std::string target_set)
            -> std::optional<std::pair<edge::EdgeSyncPipeAccess,
                                       std::optional<base::DictValue>>> {
          auto fallback = pipes.front();
          bool unavailable = false;
          for (auto& pipe : pipes) {
            auto offer = FetchPairedSyncOffer(pipe, std::nullopt);
            if (!offer) {
              unavailable = true;
              continue;
            }
            if (JoinBindingForSet(*offer, target_set))
              return std::make_pair(std::move(pipe), std::move(offer));
          }
          if (unavailable)
            return std::nullopt;
          return std::make_pair(std::move(fallback), std::optional<base::DictValue>());
        }, std::move(accesses), set);
    auto reply = base::BindOnce(
        [](base::WeakPtr<WelcomeMessageHandler> self,
           content::WeakDocumentPtr document, base::Value callback_id,
           std::string set, edge::SelectedInstallationVersion selection_revision,
           std::optional<std::pair<edge::EdgeSyncPipeAccess,
                                   std::optional<base::DictValue>>> result) {
          if (!self)
            return;
          if (!result) {
            self->paired_offer_pending_ = false;
            self->ReplyError(callback_id, "sync_unavailable", "The sync profile could not be checked.");
            return;
          }
          self->FinishReadJoinSyncBinding(document, std::move(callback_id),
                                           std::move(result->first), std::move(set),
                                           selection_revision,
                                           std::move(result->second));
        }, weak_factory_.GetWeakPtr(), frame.GetWeakDocumentPtr(),
        callback_id.Clone(), std::move(set), selection_revision);
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            std::move(fetch), std::move(reply))) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_unavailable",
                 "The sync profile could not be checked.");
    }
  }

  void FinishReadJoinSyncBinding(content::WeakDocumentPtr document,
                                 base::Value callback_id,
                                 edge::EdgeSyncPipeAccess requested,
                                 std::string set,
                                 edge::SelectedInstallationVersion selection_revision,
                                 std::optional<base::DictValue> offer) {
    paired_offer_pending_ = false;
    auto* frame = document.AsRenderFrameHostIfValid();
    auto* contents = web_ui()->GetWebContents();
    if (!IsJavascriptAllowed() || !contents || !frame ||
        frame != contents->GetPrimaryMainFrame() || !frame->IsActive() ||
        frame->GetLastCommittedURL() != GURL(kWelcomeUrl) ||
        contents->GetController().GetPendingEntry() ||
        !IsPackagedWelcomeWindow(*contents) ||
        !IsRegularProfile(contents->GetBrowserContext())) {
      return;
    }
    auto* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
    const auto live = edge::GetLiveSyncPipeAccesses();
    const auto selected = edge::GetSelectedSyncPipeAccess(*profile);
    const bool current = selection_revision == edge::SelectedInstallationRevision(*profile) &&
        selected && SamePairedInstallation(requested, *selected) &&
        requested.owner_profile_path == profile->GetPath() &&
        std::ranges::any_of(live, [&](const auto& pipe) {
          return pipe.owner_profile_path == profile->GetPath() &&
                 SamePairedAccess(requested, pipe);
        });
    if (!current) {
      if (multi_pipe_retirement_)
        multi_pipe_retirement_->Retire();
      ReplyError(callback_id, "sync_unavailable",
                 "The sync profile could not be checked.");
      return;
    }
    auto binding = offer ? JoinBindingForSet(*offer, set) : std::nullopt;
    if (!binding) {
      // The offer does not bind this set: the page moves on to the next
      // selected set, so the stash for an earlier set stays authoritative.
      ResolveJavascriptCallback(
          callback_id,
          base::DictValue().Set("ok", true).Set("value", base::Value()));
      return;
    }
    // Supersede only now, with the fetched binding in hand. A binding that
    // drifted since the previous stash discards the code result verified
    // against the old one; an unchanged binding keeps it.
    const auto previous =
        paired_offer_ ? JoinBindingForSet(*paired_offer_, set) : std::nullopt;
    if (previous && *previous != *binding) {
      DiscardVerifiedJoinKey();
    } else if (!previous) {
      // The single-offer legacy key cannot follow another stashed set.
      verified_paired_key_.reset();
    }
    paired_offer_id_ = base::Uuid::GenerateRandomV4().AsLowercaseString();
    paired_offer_ = std::move(*offer);
    paired_offer_access_ = std::move(requested);
    paired_offer_revision_ = selection_revision;
    ResolveJavascriptCallback(
        callback_id,
        base::DictValue().Set("ok", true).Set("value", std::move(*binding)));
  }

  void HandleConfirmJoinSyncBinding(const base::Value& callback_id,
                                    const base::DictValue& binding,
                                    Profile& profile,
                                    content::RenderFrameHost& frame,
                                    content::WebContents& contents) {
    const auto& set = *binding.FindString("signInSet");
    if (paired_offer_pending_ || !IsPairedSyncDocument(&frame, &contents) ||
        !paired_offer_ || paired_offer_id_.empty() ||
        !IsCurrentPairedOffer(profile, paired_offer_id_)) {
      ReplyError(callback_id, "sync_unavailable",
                 "Check the sync profile and try again.");
      return;
    }
    auto expected = JoinBindingForSet(*paired_offer_, set);
    if (!expected || *expected != binding ||
        *binding.FindString("state") != "owner-confirmation-required") {
      ReplyError(callback_id, "binding_changed",
                 "The sync profile changed. Check it and try again.");
      return;
    }
    if (!frame.ConsumeTransientUserActivation()) {
      ReplyError(callback_id, "interaction_required",
                 "Select Confirm in Welcome.");
      return;
    }
    paired_offer_pending_ = true;
    auto access = *paired_offer_access_;
    multi_pipe_retirement_ = NewGuardedJoinAttempt(frame.GetWeakDocumentPtr());
    auto fetch = base::BindOnce(&FetchPairedSyncOfferGuarded, access,
                                std::optional(paired_offer_->Clone()),
                                multi_pipe_retirement_);
    auto reply =
        base::BindOnce(&WelcomeMessageHandler::FinishConfirmJoinSyncBinding,
                       weak_factory_.GetWeakPtr(), frame.GetWeakDocumentPtr(),
                       callback_id.Clone(), access, std::move(set));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            std::move(fetch), std::move(reply))) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_unavailable",
                 "The sync profile could not be confirmed.");
    }
  }

  void FinishConfirmJoinSyncBinding(content::WeakDocumentPtr document,
                                    base::Value callback_id,
                                    edge::EdgeSyncPipeAccess requested,
                                    std::string set,
                                    std::optional<base::DictValue> offer) {
    paired_offer_pending_ = false;
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents)) {
      return;
    }
    auto* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
    auto confirmed = offer &&
                             IsCurrentPairedOffer(*profile, paired_offer_id_) &&
                             SamePairedAccess(requested, *paired_offer_access_)
                         ? JoinBindingForSet(*offer, set)
                         : std::nullopt;
    if (!confirmed || *confirmed->FindString("state") != "bound") {
      ReplyError(callback_id, "sync_unavailable",
                 "The sync profile could not be confirmed.");
      return;
    }
    paired_offer_ = std::move(*offer);
    ResolveJavascriptCallback(
        callback_id,
        base::DictValue().Set("ok", true).Set("value", std::move(*confirmed)));
  }

  void HandleSubmitJoinCode(const base::Value& callback_id,
                            const base::DictValue& args,
                            Profile& profile,
                            content::RenderFrameHost& frame,
                            content::WebContents& contents) {
    const auto& set = *args.FindString("set");
    const auto& profile_id = *args.FindString("profileId");
    if (!IsPairedSyncDocument(&frame, &contents) || !paired_offer_ ||
        paired_offer_id_.empty() ||
        !IsCurrentPairedOffer(profile, paired_offer_id_)) {
      ReplyError(callback_id, "sync_unavailable",
                 "Check the sync profile and code again.");
      return;
    }
    const auto expected = JoinBindingForSet(*paired_offer_, set);
    if (!expected || *expected->FindString("profileId") != profile_id ||
        *expected->FindString("state") != "bound") {
      ReplyError(callback_id, "binding_changed",
                 "The sync profile changed. Check it and try again.");
      return;
    }
    base::DictValue verify_args;
    verify_args.Set("offerId", paired_offer_id_);
    verify_args.Set("code", *args.FindString("code"));
    HandleVerifyPairedSyncCode(callback_id, verify_args, profile, frame,
                               contents);
  }

  void HandleLoadJoinWorkspaces(const base::Value& callback_id,
                                Profile& profile,
                                content::RenderFrameHost& frame,
                                content::WebContents& contents) {
    const edge::SelectedInstallationVersion selection_revision = edge::SelectedInstallationRevision(profile);
    if (frame.GetLastCommittedURL() != GURL(kWelcomeUrl) ||
        contents.GetController().GetPendingEntry()) {
      ReplyError(callback_id, "wrong_surface",
                 "Open Welcome to join this Mac.");
      return;
    }
    if (join_workspaces_pending_) {
      ReplyError(callback_id, "workspaces_busy",
                 "Wait for the current workspace check.");
      return;
    }
    auto requested = edge::GetSelectedSyncPipeAccess(profile);
    if (!requested || requested->owner_profile_path != profile.GetPath() ||
        !requested->lease || !requested->lease->IsLive()) {
      ReplyError(callback_id, "sync_unavailable",
                 "Check the current pairing and try again.");
      return;
    }
    std::vector<edge::EdgeSyncPipeAccess> accesses{*requested};
    for (auto& pipe : edge::GetLiveSyncPipeAccesses()) {
      if (pipe.owner_profile_path == profile.GetPath() &&
          pipe.principal == requested->principal &&
          pipe.engine_origin == requested->engine_origin &&
          pipe.lease && pipe.lease->IsLive() &&
          pipe.lease->server_id() == requested->lease->server_id() &&
          !SamePairedAccess(pipe, *requested)) {
        accesses.push_back(std::move(pipe));
      }
    }
    if (!selection_revision.session || accesses.empty() || selection_revision != edge::SelectedInstallationRevision(profile)) {
      ReplyError(callback_id, "sync_unavailable",
                 "Check the current pairing and try again.");
      return;
    }
    join_unpaired_workspaces_.clear();
    join_roster_access_.reset();
    join_roster_revision_.reset();
    join_paired_accesses_ = accesses;
    join_workspaces_pending_ = true;
    auto fetch = base::BindOnce(&FetchJoinWorkspaces, std::move(accesses));
    auto reply =
        base::BindOnce(&WelcomeMessageHandler::FinishLoadJoinWorkspaces,
                       weak_factory_.GetWeakPtr(), frame.GetWeakDocumentPtr(),
                       callback_id.Clone(), std::move(*requested),
                       selection_revision);
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            std::move(fetch), std::move(reply))) {
      join_workspaces_pending_ = false;
      ReplyError(callback_id, "workspaces_unavailable",
                 "Your workspaces could not be loaded.");
    }
  }

  void FinishLoadJoinWorkspaces(content::WeakDocumentPtr document,
                                base::Value callback_id,
                                edge::EdgeSyncPipeAccess requested,
                                edge::SelectedInstallationVersion selection_revision,
                                std::optional<base::ListValue> rows) {
    join_workspaces_pending_ = false;
    auto* frame = document.AsRenderFrameHostIfValid();
    auto* contents = web_ui()->GetWebContents();
    if (!IsJavascriptAllowed() || !contents || !frame ||
        frame != contents->GetPrimaryMainFrame() || !frame->IsActive() ||
        frame->GetLastCommittedURL() != GURL(kWelcomeUrl) ||
        contents->GetController().GetPendingEntry() ||
        !IsPackagedWelcomeWindow(*contents) ||
        !IsRegularProfile(contents->GetBrowserContext())) {
      return;
    }
    auto* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
    auto current = edge::GetSelectedSyncPipeAccess(*profile);
    const auto live_pipes = edge::GetLiveSyncPipeAccesses();
    const bool all_paired_live = std::ranges::all_of(
        join_paired_accesses_, [&](const edge::EdgeSyncPipeAccess& pipe) {
          return pipe.owner_profile_path == profile->GetPath() &&
                 std::ranges::any_of(
                     live_pipes, [&](const edge::EdgeSyncPipeAccess& live) {
                       return live.owner_profile_path == profile->GetPath() &&
                              SamePairedAccess(pipe, live);
                     });
        });
    if (selection_revision != edge::SelectedInstallationRevision(*profile) ||
        !current || current->owner_profile_path != profile->GetPath() ||
        !SamePairedAccess(requested, *current) ||
        join_paired_accesses_.empty() || !all_paired_live || !rows) {
      join_paired_accesses_.clear();
      ReplyError(callback_id, "workspaces_unavailable",
                 "Your workspaces could not be loaded.");
      return;
    }
    for (const auto& row : *rows) {
      const auto& choice = row.GetDict();
      if (!choice.FindBool("paired").value_or(false)) {
        join_unpaired_workspaces_.push_back(*choice.FindString("workspaceId"));
      }
    }
    join_roster_access_ = std::move(current);
    join_roster_revision_ = selection_revision;
    ResolveJavascriptCallback(
        callback_id,
        base::DictValue().Set("ok", true).Set("value", std::move(*rows)));
  }

  void HandlePairJoinWorkspace(const base::Value& callback_id,
                               const std::string& workspace,
                               Profile& profile,
                               content::RenderFrameHost& frame,
                               content::WebContents& contents) {
    auto* service = edge::GetEdgeSettingsService(profile);
    auto access = service ? service->GetSyncPipeAccess() : std::nullopt;
    if (!IsPairedSyncDocument(&frame, &contents) || !access ||
        !join_roster_access_ || !join_roster_revision_ ||
        *join_roster_revision_ != edge::SelectedInstallationRevision(profile) ||
        !SamePairedAccess(*access, *join_roster_access_) ||
        std::ranges::find(join_unpaired_workspaces_, workspace) ==
            join_unpaired_workspaces_.end()) {
      ReplyError(callback_id, "sync_unavailable",
                 "Check the current pairing and try again.");
      return;
    }
    if (!frame.ConsumeTransientUserActivation()) {
      ReplyError(callback_id, "interaction_required",
                 "Select Pair this workspace in Welcome.");
      return;
    }
    if (!service->PrepareWorkspaceEnrollment(workspace)) {
      ReplyError(callback_id, "sync_unavailable", "The workspace pairing could not be started.");
      return;
    }
    NavigateParams params(&profile, GURL(edge::kEdgeSettingsUrl),
                          ui::PAGE_TRANSITION_LINK);
    params.disposition = WindowOpenDisposition::kNewForegroundTab;
    params.window_action = NavigateParams::WindowAction::kShowWindow;
    params.user_gesture = true;
    Navigate(&params);
    ResolveJavascriptCallback(
        callback_id, base::DictValue().Set("ok", true).Set("value", true));
  }

  void HandleBookmarkJoinSets(const base::Value& callback_id,
                              const base::ListValue& sets,
                              Profile& profile,
                              content::RenderFrameHost& frame,
                              content::WebContents& contents) {
    if (paired_offer_pending_ || !IsPairedSyncDocument(&frame, &contents) ||
        !paired_offer_ || paired_offer_id_.empty() ||
        !IsCurrentPairedOffer(profile, paired_offer_id_)) {
      ReplyError(callback_id, "sync_unavailable",
                 "Check the sync profile and try again.");
      return;
    }
    const auto* principal = paired_offer_->FindString("principal");
    if (!principal || sets.size() > 64) {
      ReplyError(callback_id, "binding_changed",
                 "The sync profile changed. Check it and try again.");
      return;
    }
    std::set<std::string> requested;
    for (const auto& value : sets) {
      const auto* set = value.GetIfString();
      const auto it = set ? verified_join_keys_.find(*set) : verified_join_keys_.end();
      const auto* verified_principal = it != verified_join_keys_.end()
          ? it->second.offer.FindString("principal") : nullptr;
      if (!set || !requested.insert(*set).second || it == verified_join_keys_.end() ||
          !verified_principal || *verified_principal != *principal ||
          !JoinVerifiedKeyForOffer(it->second.offer)) {
        ReplyError(callback_id, "binding_changed", "The sync profile changed. Check it and try again.");
        return;
      }
    }
    auto* local_state =
        g_browser_process ? g_browser_process->local_state() : nullptr;
    auto* manager =
        g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!principal || !local_state || !manager) {
      ReplyError(callback_id, "bookmark_sets_unavailable",
                 "This Mac's bookmarks could not be checked.");
      return;
    }
    const auto& mappings =
        local_state->GetDict(prefs::kMagicanWorkspaceProfiles);
    std::vector<std::pair<std::string, std::string>> directories;
    for (const auto& value : sets) {
      const auto* set = value.GetIfString();
      const auto* mapped =
          set ? mappings.FindString(*principal + "/" + *set) : nullptr;
      const bool duplicate =
          mapped && std::ranges::any_of(directories, [&](const auto& entry) {
            return entry.second == *mapped;
          });
      if (mapped && !duplicate) {
        directories.emplace_back(*set, *mapped);
      }
    }
    if (directories.empty()) {
      // No local profile for any requested set: none can have bookmarks.
      ResolveJavascriptCallback(
          callback_id,
          base::DictValue().Set("ok", true).Set("value", base::ListValue()));
      return;
    }
    LoadBookmarkJoinSetProfiles(frame.GetWeakDocumentPtr(), callback_id.Clone(),
                                paired_offer_id_, std::move(directories),
                                /*next=*/0, base::ListValue());
  }

  void LoadBookmarkJoinSetProfiles(
      content::WeakDocumentPtr document,
      base::Value callback_id,
      std::string offer_id,
      std::vector<std::pair<std::string, std::string>> directories,
      size_t next,
      base::ListValue matches) {
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents)) {
      return;
    }
    auto* owner = Profile::FromBrowserContext(contents->GetBrowserContext());
    if (!IsCurrentPairedOffer(*owner, offer_id)) {
      ReplyError(callback_id, "sync_unavailable",
                 "The sign-in set or pairing changed.");
      return;
    }
    if (next == directories.size()) {
      ResolveJavascriptCallback(
          callback_id,
          base::DictValue().Set("ok", true).Set("value", std::move(matches)));
      return;
    }
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager) {
      ReplyError(callback_id, "sync_unavailable",
                 "The sign-in set or pairing changed.");
      return;
    }
    // Materialize the path before moving `directories` into the callback:
    // argument evaluation order is unspecified, and indexing the moved-from
    // vector would crash (or read the wrong entry).
    const auto path = manager->user_data_dir().Append(
        base::FilePath::FromUTF8Unsafe(directories[next].second));
    manager->LoadProfileByPath(
        path, /*incognito=*/false,
        base::BindOnce(&WelcomeMessageHandler::FinishBookmarkJoinSetProfile,
                       weak_factory_.GetWeakPtr(), document,
                       std::move(callback_id), std::move(offer_id),
                       std::move(directories), next, std::move(matches)));
  }

  void FinishBookmarkJoinSetProfile(
      content::WeakDocumentPtr document,
      base::Value callback_id,
      std::string offer_id,
      std::vector<std::pair<std::string, std::string>> directories,
      size_t next,
      base::ListValue matches,
      Profile* target) {
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents)) {
      return;
    }
    auto* owner = Profile::FromBrowserContext(contents->GetBrowserContext());
    if (!IsCurrentPairedOffer(*owner, offer_id)) {
      ReplyError(callback_id, "sync_unavailable",
                 "The sign-in set or pairing changed.");
      return;
    }
    auto* local_state = g_browser_process ? g_browser_process->local_state() : nullptr;
    const auto* principal = paired_offer_->FindString("principal");
    const auto* mapped =
        local_state && principal
            ? local_state->GetDict(prefs::kMagicanWorkspaceProfiles)
                  .FindString(*principal + "/" + directories[next].first)
            : nullptr;
    if (!mapped || *mapped != directories[next].second ||
        (target && target->GetPath().BaseName().AsUTF8Unsafe() != *mapped)) {
      ReplyError(callback_id, "sync_unavailable",
                 "The sign-in set or pairing changed.");
      return;
    }
    // A null target means the mapped profile failed to load: that is an
    // unknown read, not an empty one, so it must not coerce to "no
    // bookmarks".
    const auto has_bookmarks = target ? ProfileHasBookmarks(*target)
                                      : std::optional<bool>(std::nullopt);
    if (!has_bookmarks) {
      // The host cannot tell whether this set holds bookmarks: fail the read
      // (the JoinHost contract rejects an unknown answer) instead of letting
      // the picker treat an unloaded model as "no bookmarks".
      ReplyError(callback_id, "bookmark_sets_unavailable",
                 "This Mac's bookmarks could not be checked.");
      return;
    }
    if (*has_bookmarks) {
      matches.Append(directories[next].first);
    }
    LoadBookmarkJoinSetProfiles(document, std::move(callback_id),
                                std::move(offer_id), std::move(directories),
                                next + 1, std::move(matches));
  }

  void HandleBookmarkJoinChoice(const base::Value& callback_id,
                                const base::DictValue& args,
                                Profile& profile,
                                content::RenderFrameHost& frame,
                                content::WebContents& contents) {
    const auto* set = args.FindString("set");
    const auto* choice = args.FindString("choice");
    const auto it = set ? verified_join_keys_.find(*set) : verified_join_keys_.end();
    const auto* principal = paired_offer_ ? paired_offer_->FindString("principal") : nullptr;
    const auto* verified_principal = it != verified_join_keys_.end()
        ? it->second.offer.FindString("principal") : nullptr;
    const auto* workspace = it != verified_join_keys_.end()
        ? it->second.offer.FindString("workspace_id") : nullptr;
    const auto live = edge::GetLiveSyncPipeAccesses();
    if (!set || !choice || (*choice != "keep" && *choice != "replace") ||
        !IsPairedSyncDocument(&frame, &contents) || !paired_offer_ ||
        paired_offer_id_.empty() || !IsCurrentPairedOffer(profile, paired_offer_id_) ||
        it == verified_join_keys_.end() || !principal || !verified_principal ||
        *principal != *verified_principal || !workspace ||
        !JoinVerifiedKeyForOffer(it->second.offer) ||
        std::ranges::none_of(live, [&](const auto& pipe) {
          return pipe.owner_profile_path == profile.GetPath() && pipe.workspace == *workspace &&
                 pipe.lease && pipe.lease->IsLive();
        })) {
      ReplyError(callback_id, "sync_unavailable", "Check the sync profile and code again.");
      return;
    }
    // The click records intent only. No bookmark or sync preference changes
    // occur before the complete stamped membership plan is durable.
    pending_bookmark_choices_.Set(*set, *choice);
    ResolveJavascriptCallback(callback_id,
        base::DictValue().Set("ok", true).Set("value", true));
  }

  // Whether the offer's non-Personal sign-in set can be created fresh on
  // this Mac: no local mapping yet, this Mac's own profile is a valid
  // personal owner, and profile creation is allowed. Mirrors the workspace
  // switcher's fresh-set preconditions (ResolveSignInProfile).
  bool FreshJoinSetCreatable(const Profile& owner,
                             const base::DictValue& offer) {
    const auto* principal = offer.FindString("principal");
    const auto* workspace = offer.FindString("workspace_id");
    const auto* binding = offer.FindDict("binding");
    const auto* set = binding ? binding->FindString("sign_in_set") : nullptr;
    const auto* slot = offer.FindDict("profile");
    const auto* id = slot ? slot->FindString("id") : nullptr;
    auto* manager =
        g_browser_process ? g_browser_process->profile_manager() : nullptr;
    auto* local_state =
        g_browser_process ? g_browser_process->local_state() : nullptr;
    if (!principal || principal->empty() ||
        principal->find('/') != std::string::npos || !workspace || !binding ||
        !set || set->empty() || *set == "personal" ||
        set->find('/') != std::string::npos || !id ||
        !sync::IsValidSyncProfileId(*id) ||
        !slot->FindBool("confirmed").value_or(false) || !manager ||
        !local_state || !profiles::IsProfileCreationAllowed()) {
      return false;
    }
    const auto& mappings =
        local_state->GetDict(prefs::kMagicanWorkspaceProfiles);
    const auto owner_directory = owner.GetPath().BaseName().AsUTF8Unsafe();
    const auto* owner_entry =
        manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(
            owner.GetPath());
    const auto* mapped_owner = mappings.FindString(*principal + "/personal");
    return owner.GetPath().DirName() == manager->user_data_dir() &&
           owner_entry && !owner_entry->IsMagicanSignInSet() &&
           !owner_entry->IsSigninRequired() &&
           (!mapped_owner || *mapped_owner == owner_directory) &&
           !mappings.contains(*principal + "/" + *set);
  }

  // The offer's set is enrollable on this Mac, either against an existing
  // local mapping or by creating the set fresh.
  bool JoinTargetAvailableOrCreatable(const Profile& owner,
                                      const base::DictValue& offer,
                                      const edge::EdgeSyncPipeAccess& access) {
    return ResolvePairedBookmarkTarget(owner, offer, access).has_value() ||
           FreshJoinSetCreatable(owner, offer);
  }

  void HandleFinishJoin(const base::Value& callback_id,
                        const base::ListValue& workspace_ids,
                        const base::DictValue& set_modes,
                        Profile& profile,
                        content::RenderFrameHost& frame,
                        content::WebContents& contents) {
    if (paired_offer_pending_ || !IsPairedSyncDocument(&frame, &contents) ||
        !paired_offer_ || paired_offer_id_.empty() ||
        !IsCurrentPairedOffer(profile, paired_offer_id_)) {
      ReplyError(callback_id, "sync_unavailable",
                 "Check the sync profile and try again.");
      return;
    }
    if (!frame.ConsumeTransientUserActivation()) {
      ReplyError(callback_id, "interaction_required", "Select Join in Welcome.");
      return;
    }
    paired_offer_pending_ = true;
    requested_join_modes_ = set_modes.Clone();
    const auto document = frame.GetWeakDocumentPtr();
    multi_pipe_retirement_ = NewGuardedJoinAttempt(document);
    auto work = base::BindOnce(
        [](base::FilePath owner, std::vector<edge::EdgeSyncPipeAccess> accesses,
           base::ListValue selection, base::DictValue primary,
           base::DictValue modes, base::DictValue choices, bool resume_needed,
           scoped_refptr<PairedJoinAttempt> attempt) -> std::optional<RecoveredPairedPlan> {
          const auto saved = ReadPairedJoinJournal(owner);
          if (saved.state == PairedJournalState::kError)
            return std::nullopt;
          if (saved.state == PairedJournalState::kCompleted && !resume_needed) {
            // The user explicitly chose a new join after the earlier one was
            // confirmed. Retire its fallback before a new resume marker is
            // written, so an interrupted new publication cannot resurrect it.
            return DiscardCompletedPairedJoinJournal(owner, saved.record)
                       ? std::optional<RecoveredPairedPlan>(RecoveredPairedPlan())
                       : std::nullopt;
          }
          if (saved.state == PairedJournalState::kPresent ||
              saved.state == PairedJournalState::kCompleted) {
            const auto plan = base::JSONReader::ReadDict(saved.record, base::JSON_PARSE_RFC);
            const auto* saved_modes = plan ? plan->FindDict("set_modes") : nullptr;
            const auto* saved_choices = plan ? plan->FindDict("bookmark_choices") : nullptr;
            const auto* recorded_primary = plan ? plan->FindDict("primary_offer") : nullptr;
            if (!saved_modes || !saved_choices || !recorded_primary ||
                *saved_modes != modes ||
                std::ranges::any_of(choices, [&](const auto& entry) {
                  const auto* original = saved_choices->Find(entry.first);
                  return !original || *original != entry.second;
                }))
              return std::nullopt;
          }
          return ReconcilePairedJoinJournal(owner, accesses, selection, primary,
                                            true, attempt, /*allow_replay=*/true);
        }, profile.GetPath(), edge::GetLiveSyncPipeAccesses(),
        workspace_ids.Clone(), paired_offer_->Clone(), requested_join_modes_.Clone(),
        pending_bookmark_choices_.Clone(),
        profile.GetPrefs()->GetBoolean(sync::kResumePairedJoinPlanPref),
        multi_pipe_retirement_);
    auto reply = base::BindOnce(
        &WelcomeMessageHandler::FinishJoinRecovery, weak_factory_.GetWeakPtr(),
        document, callback_id.Clone(), workspace_ids.Clone());
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives(),
                        base::TaskPriority::USER_VISIBLE},
            std::move(work), std::move(reply))) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_unavailable", "The join could not be checked.");
    }
  }

  void FinishJoinRecovery(content::WeakDocumentPtr document,
                          base::Value callback_id,
                          base::ListValue workspace_ids,
                          std::optional<RecoveredPairedPlan> resolved) {
    auto* contents = web_ui()->GetWebContents();
    auto* frame = document.AsRenderFrameHostIfValid();
    if (!IsPairedSyncDocument(frame, contents))
      return;
    auto* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
    if (!resolved || !profile ||
        !IsCurrentPairedOffer(*profile, paired_offer_id_)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown",
                 "The earlier join could not be confirmed. Check the paired Mac and try again.");
      return;
    }
    if (!resolved->first.empty()) {
      const auto journal = base::JSONReader::ReadDict(resolved->first, base::JSON_PARSE_RFC);
      const auto* rows = journal ? journal->FindList("attempts") : nullptr;
      const auto pipes = edge::GetLiveSyncPipeAccesses();
      multi_pipe_receipt_accesses_.clear();
      for (const auto& entry : resolved->second)
        multi_pipe_receipt_accesses_.push_back(entry.first);
      std::vector<PairedWorkspaceEnrollment> recovered;
      std::optional<base::DictValue> recorded_primary;
      std::optional<edge::EdgeSyncPipeAccess> recorded_primary_access;
      if (!rows || rows->size() != resolved->second.size()) {
        paired_offer_pending_ = false;
        ReplyError(callback_id, "sync_outcome_unknown", "The earlier join could not be confirmed.");
        return;
      }
      for (size_t index = 0; index < rows->size(); ++index) {
        const auto* row = (*rows)[index].GetIfDict();
        const auto is_primary = row ? row->FindBool("is_primary") : std::nullopt;
        auto& [captured, offer] = resolved->second[index];
        const bool still_current = std::ranges::any_of(pipes, [&](const auto& live) {
          return live.owner_profile_path == profile->GetPath() &&
                 SamePairedAccess(captured, live);
        });
        if (!is_primary || !still_current) {
          paired_offer_pending_ = false;
          ReplyError(callback_id, "sync_outcome_unknown", "The paired workspace is unavailable.");
          return;
        }
        if (*is_primary) {
          recorded_primary = offer.Clone();
          recorded_primary_access = captured;
        } else {
          recovered.emplace_back(std::move(captured), std::move(offer));
        }
      }
      const auto required_code = journal->FindBool("requires_verified_code");
      const auto* modes = journal->FindDict("set_modes");
      const auto* choices = journal->FindDict("bookmark_choices");
      if (!required_code || !modes || *modes != requested_join_modes_ || !choices ||
          std::ranges::any_of(pending_bookmark_choices_, [&](const auto& entry) {
            const auto* original = choices->Find(entry.first);
            return !original || *original != entry.second;
          }) ||
          !recorded_primary || !recorded_primary_access) {
        paired_offer_pending_ = false;
        ReplyError(callback_id, "sync_outcome_unknown", "The earlier join could not be confirmed.");
        return;
      }
      // The user may have verified sets in a different order after restart.
      // Restore the journal's primary only after its exact worker-validated
      // lease and every other row have survived the UI handoff.
      paired_offer_ = std::move(recorded_primary);
      paired_offer_access_ = std::move(recorded_primary_access);
      pending_join_requires_code_ = *required_code;
      pending_join_modes_ = modes->Clone();
      pending_bookmark_choices_ = choices->Clone();
      pending_join_selection_ = workspace_ids.Clone();
      multi_pipe_journal_ = std::move(resolved->first);
      auto missing_key = [&](const base::DictValue& offer) {
        const auto* binding = offer.FindDict("binding");
        const auto* set = binding ? binding->FindString("sign_in_set") : nullptr;
        return !set || (pending_join_modes_.FindBool(*set).value_or(false) &&
                        !JoinVerifiedKeyForOffer(offer));
      };
      if (missing_key(*paired_offer_) || std::ranges::any_of(recovered, [&](const auto& entry) {
            return missing_key(entry.second);
          })) {
        paired_offer_pending_ = false;
        ReplyError(callback_id, "wrong_code", "Verify the sync code again to continue.");
        return;
      }
      multi_pipe_staged_.clear();
      multi_pipe_requires_restart_ = false;
      SettleNextSecondaryJoinSet(document, std::move(callback_id),
                                 std::move(recovered), 0);
      return;
    }
    paired_offer_pending_ = false;
    // No journal exists, so a pre-send crash or definite non-send cannot
    // leave the persistent startup entry behind indefinitely.
    profile->GetPrefs()->ClearPref(sync::kResumePairedJoinPlanPref);
    profile->GetPrefs()->CommitPendingWrite();
    HandleFinishJoinReady(callback_id, workspace_ids, *profile, *frame, *contents);
  }

  void HandleFinishJoinReady(const base::Value& callback_id,
                             const base::ListValue& workspace_ids,
                             Profile& profile,
                             content::RenderFrameHost& frame,
                             content::WebContents& contents) {
    if (paired_offer_pending_ || !IsPairedSyncDocument(&frame, &contents) ||
        !paired_offer_ || paired_offer_id_.empty() ||
        !IsCurrentPairedOffer(profile, paired_offer_id_)) {
      ReplyError(callback_id, "sync_unavailable",
                 "Check the sync profile and try again.");
      return;
    }
    const auto* workspace = paired_offer_->FindString("workspace_id");
    if (workspace && *workspace == paired_offer_access_->workspace &&
        workspace_ids.size() == 1 &&
        workspace_ids.front().GetString() == *workspace) {
      // A single selected Workspace still needs a stamped durable plan;
      // the first membership write must never use the legacy bare POST.
      paired_offer_pending_ = true;
      pending_join_selection_ = workspace_ids.Clone();
      ConfirmMultiPipeOffers(frame.GetWeakDocumentPtr(), callback_id.Clone(),
                             std::vector<PairedWorkspaceEnrollment>());
      return;
    }

    // Already-paired multi-Workspace enrollment: every selected Workspace
    // must be covered by a live paired pipe (or be the primary set being
    // created), and the extra paired sets enroll through their own pipes
    // before the primary set settles.
    if (!workspace || workspace_ids.empty() || workspace_ids.size() > 64 ||
        join_paired_accesses_.empty()) {
      ReplyError(callback_id, "wrong_workspaces",
                 "Choose the workspaces for this Mac and try again.");
      return;
    }
    std::vector<std::string> selected_ids;
    for (const auto& value : workspace_ids) {
      const auto* id = value.GetIfString();
      if (!id || id->empty() ||
          std::ranges::find(selected_ids, *id) != selected_ids.end() ||
          (*id != *workspace &&
           std::ranges::none_of(
               join_paired_accesses_, [&](const edge::EdgeSyncPipeAccess& pipe) {
                 return pipe.owner_profile_path == profile.GetPath() &&
                        pipe.workspace == *id;
               }))) {
        ReplyError(callback_id, "wrong_workspaces",
                   "Choose the workspaces for this Mac and try again.");
        return;
      }
      selected_ids.push_back(*id);
    }
    // A secondary-only selection must never enroll and settle the primary.
    if (std::ranges::find(selected_ids, *workspace) == selected_ids.end()) {
      ReplyError(callback_id, "wrong_workspaces",
                 "Keep this Mac's workspace selected to join together.");
      return;
    }
    const auto live_pipes = edge::GetLiveSyncPipeAccesses();
    std::vector<edge::EdgeSyncPipeAccess> extra_pipes;
    for (const auto& pipe : join_paired_accesses_) {
      if (std::ranges::find(selected_ids, pipe.workspace) == selected_ids.end())
        continue;
      if (pipe.owner_profile_path != profile.GetPath() ||
          std::ranges::none_of(
              live_pipes, [&](const edge::EdgeSyncPipeAccess& live) {
                return live.owner_profile_path == profile.GetPath() &&
                       SamePairedAccess(pipe, live);
              })) {
        ReplyError(callback_id, "sync_unavailable",
                   "Check the current pairing and try again.");
        return;
      }
      if (std::ranges::find(selected_ids, pipe.workspace) !=
              selected_ids.end() &&
          pipe.workspace != *workspace) {
        extra_pipes.push_back(pipe);
      }
    }
    if (extra_pipes.empty()) {
      ReplyError(callback_id, "wrong_workspaces", "The selected paired workspaces are unavailable.");
      return;
    }

    paired_offer_pending_ = true;
    pending_join_selection_ = workspace_ids.Clone();
    pending_join_requires_code_ = JoinVerifiedKeyForOffer(*paired_offer_).has_value();
    auto fetch = base::BindOnce(&FetchPairedSyncOffers, std::move(extra_pipes),
                                std::optional<base::DictValue>());
    auto reply = base::BindOnce(&WelcomeMessageHandler::ConfirmMultiPipeOffers,
                                weak_factory_.GetWeakPtr(),
                                frame.GetWeakDocumentPtr(),
                                callback_id.Clone());
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            std::move(fetch), std::move(reply))) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_unavailable",
                 "The join could not be confirmed on the engine.");
    }
  }

  void ConfirmMultiPipeOffers(
      content::WeakDocumentPtr document,
      base::Value callback_id,
      std::optional<std::vector<PairedWorkspaceEnrollment>> offers) {
    auto* contents = web_ui()->GetWebContents();
    auto* owner = contents
                      ? Profile::FromBrowserContext(contents->GetBrowserContext())
                      : nullptr;
    // Re-check the initiating document, the confirmed primary offer and every
    // pipe on the UI thread before any remote membership write is sent.
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(),
                              contents) ||
        !owner || !IsCurrentPairedOffer(*owner, paired_offer_id_) ||
        !offers) {
      paired_offer_pending_ = false;
      if (IsPairedSyncDocument(document.AsRenderFrameHostIfValid(),
                               contents)) {
        ReplyError(callback_id, "sync_unavailable",
                   "The join could not be confirmed on the engine.");
      }
      return;
    }
    const auto live_pipes = edge::GetLiveSyncPipeAccesses();
    for (const auto& [pipe, offer] : *offers) {
      if (pipe.owner_profile_path != owner->GetPath() || !pipe.lease ||
          !paired_offer_access_->lease ||
          pipe.principal != paired_offer_access_->principal ||
          pipe.engine_origin != paired_offer_access_->engine_origin ||
          pipe.lease->server_id() != paired_offer_access_->lease->server_id() ||
          pipe.workspace == paired_offer_access_->workspace ||
          std::ranges::none_of(
              live_pipes, [&](const edge::EdgeSyncPipeAccess& live) {
                return live.owner_profile_path == owner->GetPath() &&
                       SamePairedAccess(pipe, live);
              })) {
        paired_offer_pending_ = false;
        ReplyError(callback_id, "sync_unavailable",
                   "The join could not be confirmed on the engine.");
        return;
      }
    }
    std::vector<base::DictValue> preflight;
    for (const auto& entry : *offers)
      preflight.push_back(entry.second.Clone());
    preflight.push_back(paired_offer_->Clone());
    if (!ValidatePairedOffersBySignInSet(std::move(preflight))) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "wrong_sign_in_set", "The selected sign-in sets changed.");
      return;
    }
    pending_join_modes_ = requested_join_modes_.Clone();
    base::DictValue available_modes;
    auto remember_mode = [&](const base::DictValue& offer) {
      const auto* set = offer.FindDict("binding")->FindString("sign_in_set");
      const bool verified = JoinVerifiedKeyForOffer(offer).has_value();
      available_modes.Set(*set,
          available_modes.FindBool(*set).value_or(false) || verified);
    };
    for (const auto& entry : *offers)
      remember_mode(entry.second);
    remember_mode(*paired_offer_);
    if (pending_join_modes_.size() != available_modes.size() ||
        std::ranges::any_of(pending_join_modes_, [&](const auto& entry) {
          const auto available = available_modes.FindBool(entry.first);
          return !available || (entry.second.GetBool() && !*available);
        })) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "wrong_code", "Verify the sync code again to continue.");
      return;
    }
    const auto* primary_set = paired_offer_->FindDict("binding")->FindString("sign_in_set");
    pending_join_requires_code_ = pending_join_modes_.FindBool(*primary_set).value_or(false);
    for (const auto& entry : pending_bookmark_choices_) {
      if (!pending_join_modes_.FindBool(entry.first).value_or(false)) {
        paired_offer_pending_ = false;
        ReplyError(callback_id, "sync_unavailable", "The selected bookmark choices could not be prepared.");
        return;
      }
    }
    PrepareMultiPipeTargets(document, std::move(callback_id),
                            std::move(*offers), 0);
  }

  // Pre-create missing local sets and durably publish their mappings before
  // any membership write. A restart after an admitted write therefore finds
  // the same target through the ordinary resolver.
  void PrepareMultiPipeTargets(content::WeakDocumentPtr document,
                               base::Value callback_id,
                               std::vector<PairedWorkspaceEnrollment> offers,
                               size_t next) {
    auto* contents = web_ui()->GetWebContents();
    auto* owner = contents ? Profile::FromBrowserContext(contents->GetBrowserContext()) : nullptr;
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents) ||
        !owner || !paired_offer_ || !paired_offer_access_ ||
        !IsCurrentPairedOffer(*owner, paired_offer_id_)) {
      paired_offer_pending_ = false;
      return;
    }
    if (next > offers.size()) {
      owner->GetPrefs()->SetBoolean(sync::kResumePairedJoinPlanPref, true);
      owner->GetPrefs()->CommitPendingWrite(base::BindOnce(
          &WelcomeMessageHandler::StartMultiPipeOffers, weak_factory_.GetWeakPtr(),
          document, std::move(callback_id), std::move(offers)));
      return;
    }
    const auto& pipe = next == offers.size() ? *paired_offer_access_ : offers[next].first;
    const auto& offer = next == offers.size() ? *paired_offer_ : offers[next].second;
    const auto live = edge::GetLiveSyncPipeAccesses();
    if (pipe.owner_profile_path != owner->GetPath() ||
        std::ranges::none_of(live, [&](const auto& item) {
          return item.owner_profile_path == owner->GetPath() && SamePairedAccess(pipe, item);
        })) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_unavailable", "A paired workspace is unavailable.");
      return;
    }
    if (ResolvePairedBookmarkTarget(*owner, offer, pipe)) {
      PrepareMultiPipeTargets(document, std::move(callback_id), std::move(offers), next + 1);
      return;
    }
    if (!FreshJoinSetCreatable(*owner, offer)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "wrong_sign_in_set", "The local sign-in set could not be opened.");
      return;
    }
    const auto* principal = offer.FindString("principal");
    const auto* set = offer.FindDict("binding")->FindString("sign_in_set");
    auto* manager = g_browser_process->profile_manager();
    const std::string key = *principal + "/" + *set;
    const auto path = manager->GenerateNextProfileDirectoryPath();
    manager->CreateProfileAsync(path, base::BindOnce(
        &WelcomeMessageHandler::FinishPrepareMultiPipeTarget,
        weak_factory_.GetWeakPtr(), document, std::move(callback_id),
        std::move(offers), next, key, path));
  }

  void FinishPrepareMultiPipeTarget(content::WeakDocumentPtr document,
                                    base::Value callback_id,
                                    std::vector<PairedWorkspaceEnrollment> offers,
                                    size_t next, std::string key,
                                    base::FilePath path, Profile* target) {
    auto* contents = web_ui()->GetWebContents();
    auto* owner = contents ? Profile::FromBrowserContext(contents->GetBrowserContext()) : nullptr;
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents) ||
        !owner || !manager || !local || !target || !target->IsRegularProfile() ||
        target->GetPath() != path || next > offers.size() || !paired_offer_ ||
        !paired_offer_access_ || !IsCurrentPairedOffer(*owner, paired_offer_id_)) {
      paired_offer_pending_ = false;
      if (IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents))
        ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for its pairing. Try again.");
      return;
    }
    const auto& pipe = next == offers.size() ? *paired_offer_access_ : offers[next].first;
    const auto& offer = next == offers.size() ? *paired_offer_ : offers[next].second;
    const auto live = edge::GetLiveSyncPipeAccesses();
    auto* entry = manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path);
    const auto directory = path.BaseName().AsUTF8Unsafe();
    const auto& mappings = local->GetDict(prefs::kMagicanWorkspaceProfiles);
    if (!entry || entry->IsSigninRequired() || !FreshJoinSetCreatable(*owner, offer) ||
        std::ranges::none_of(live, [&](const auto& item) {
          return item.owner_profile_path == owner->GetPath() && SamePairedAccess(pipe, item);
        }) || mappings.contains(key) || std::ranges::any_of(mappings, [&](const auto& item) {
          return item.second.is_string() && item.second.GetString() == directory;
        })) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "wrong_sign_in_set", "The local sign-in set changed.");
      return;
    }
    entry->SetIsMagicanSignInSet();
    {
      ScopedDictPrefUpdate update(local, prefs::kMagicanWorkspaceProfiles);
      update->Set(key, directory);
      const auto personal_key = key.substr(0, key.rfind('/')) + "/personal";
      if (!update->contains(personal_key))
        update->Set(personal_key, owner->GetPath().BaseName().AsUTF8Unsafe());
    }
    local->CommitPendingWrite(base::BindOnce(
        &WelcomeMessageHandler::VerifyPreparedMultiPipeTarget,
        weak_factory_.GetWeakPtr(), document, std::move(callback_id),
        std::move(offers), next, std::move(key), directory));
  }

  void VerifyPreparedMultiPipeTarget(content::WeakDocumentPtr document,
                                    base::Value callback_id,
                                    std::vector<PairedWorkspaceEnrollment> offers,
                                    size_t next, std::string key,
                                    std::string directory) {
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager) {
      paired_offer_pending_ = false;
      return;
    }
    auto work = base::BindOnce(&VerifyPairedJoinMapping,
                               manager->user_data_dir(), key, directory);
    auto [done, refused] = base::SplitOnceCallback(base::BindOnce(
        &WelcomeMessageHandler::FinishPreparedMultiPipeTarget,
        weak_factory_.GetWeakPtr(), document, std::move(callback_id),
        std::move(offers), next));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives(),
                        base::TaskPriority::USER_VISIBLE},
            std::move(work), std::move(done)))
      std::move(refused).Run(false);
  }

  void FinishPreparedMultiPipeTarget(content::WeakDocumentPtr document,
                                    base::Value callback_id,
                                    std::vector<PairedWorkspaceEnrollment> offers,
                                    size_t next, bool verified) {
    if (!verified) {
      paired_offer_pending_ = false;
      if (IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), web_ui()->GetWebContents()))
        ReplyError(callback_id, "wrong_sign_in_set", "The local sign-in set could not be saved.");
      return;
    }
    PrepareMultiPipeTargets(document, std::move(callback_id), std::move(offers), next);
  }

  void StartMultiPipeOffers(content::WeakDocumentPtr document,
                            base::Value callback_id,
                            std::vector<PairedWorkspaceEnrollment> offers) {
    auto* contents = web_ui()->GetWebContents();
    auto* owner = contents ? Profile::FromBrowserContext(contents->GetBrowserContext()) : nullptr;
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents) ||
        !owner || !IsCurrentPairedOffer(*owner, paired_offer_id_)) {
      paired_offer_pending_ = false;
      if (IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents))
        ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for its pairing. Try again.");
      return;
    }
    multi_pipe_retirement_ = NewGuardedJoinAttempt(document);
    auto enroll = base::BindOnce(
        [](std::vector<PairedWorkspaceEnrollment> entries,
           base::ListValue selected, edge::EdgeSyncPipeAccess primary_access,
           base::DictValue primary_offer, bool requires_code,
           base::DictValue set_modes, base::DictValue choices,
           scoped_refptr<PairedJoinAttempt> retirement) {
          std::string journal;
          const auto outcome = JoinPairedMemberships(
              entries, selected, primary_access, primary_offer, requires_code,
              set_modes, choices, std::move(retirement), &journal);
          return std::make_pair(std::move(entries),
                                std::make_pair(outcome, std::move(journal)));
        },
        std::move(offers), pending_join_selection_.Clone(),
        *paired_offer_access_, paired_offer_->Clone(), pending_join_requires_code_,
        pending_join_modes_.Clone(), pending_bookmark_choices_.Clone(),
        multi_pipe_retirement_);
    auto reply = base::BindOnce(
        [](base::WeakPtr<WelcomeMessageHandler> self,
           content::WeakDocumentPtr document, base::Value callback_id,
           std::pair<std::vector<PairedWorkspaceEnrollment>,
                     std::pair<PairedJoinOutcome, std::string>> result) {
          if (self) {
            self->multi_pipe_journal_ = std::move(result.second.second);
            self->FinishMultiPipeJoin(document, std::move(callback_id),
                                      std::move(result.first), result.second.first);
          }
        },
        weak_factory_.GetWeakPtr(), document, callback_id.Clone());
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            std::move(enroll), std::move(reply))) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_unavailable",
                 "The join could not be confirmed on the engine.");
    }
  }

  void FinishMultiPipeJoin(
      content::WeakDocumentPtr document,
      base::Value callback_id,
      std::vector<PairedWorkspaceEnrollment> enrolled,
      PairedJoinOutcome outcome) {
    auto* contents = web_ui()->GetWebContents();
    auto* owner = contents
                      ? Profile::FromBrowserContext(contents->GetBrowserContext())
                      : nullptr;
    if (outcome == PairedJoinOutcome::kMayHaveWritten) {
      // The worker ended; permit an explicit retry through the retained plan.
      // The journal still fences any blind or legacy membership write.
      paired_offer_pending_ = false;
      if (IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents)) {
        ReplyError(callback_id, "sync_outcome_unknown",
                   "The join could not be confirmed. Check the paired Mac before trying again.");
      }
      return;
    }
    if (outcome != PairedJoinOutcome::kJoined ||
        !IsPairedSyncDocument(document.AsRenderFrameHostIfValid(),
                              contents) ||
        !owner || !IsCurrentPairedOffer(*owner, paired_offer_id_)) {
      paired_offer_pending_ = false;
      if (IsPairedSyncDocument(document.AsRenderFrameHostIfValid(),
                               contents)) {
        ReplyError(callback_id, "sync_unavailable",
                   "The join could not be confirmed on the engine.");
      }
      return;
    }
    multi_pipe_staged_.clear();
    multi_pipe_requires_restart_ = false;
    multi_pipe_receipt_accesses_.clear();
    for (const auto& entry : enrolled)
      multi_pipe_receipt_accesses_.push_back(entry.first);
    multi_pipe_receipt_accesses_.push_back(*paired_offer_access_);
    SettleNextSecondaryJoinSet(document, std::move(callback_id),
                               std::move(enrolled), /*next=*/0);
  }

  // Settles each selected secondary Workspace's local profile before the
  // primary set finishes, so the UI reports applied only when every selected
  // Workspace has both remote membership and a staged local profile.
  void SettleNextSecondaryJoinSet(
      content::WeakDocumentPtr document,
      base::Value callback_id,
      std::vector<PairedWorkspaceEnrollment> enrolled,
      size_t next) {
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(),
                              contents)) {
      paired_offer_pending_ = false;
      return;
    }
    auto* owner = Profile::FromBrowserContext(contents->GetBrowserContext());
    if (!owner || !IsCurrentPairedOffer(*owner, paired_offer_id_)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_unavailable",
                 "The join could not be confirmed on the engine.");
      return;
    }
    if (next >= enrolled.size()) {
      if (multi_pipe_journal_.empty()) {
        paired_offer_pending_ = false;
        ReplyError(callback_id, "sync_outcome_unknown",
                   "The join is waiting for local confirmation.");
        return;
      }
      auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
      if (!manager) {
        paired_offer_pending_ = false;
        ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for local confirmation.");
        return;
      }
      std::vector<std::pair<base::FilePath, PairedBookmarkTarget>> staged_copy;
      for (const auto& [path, target] : multi_pipe_staged_) {
        staged_copy.emplace_back(path, PairedBookmarkTarget{
            target.sync_id, target.mapping_key, target.directory, target.personal,
            target.pending.Clone()});
      }
      auto work = base::BindOnce(
          [](base::FilePath owner_path, base::FilePath user_data,
             std::string journal, bool require_resume,
             std::vector<std::pair<base::FilePath, PairedBookmarkTarget>> staged,
             scoped_refptr<PairedJoinAttempt> attempt) {
            std::vector<PairedJoinPrefExpectation> expected;
            for (auto& [path, target] : staged) {
              if (!VerifyPairedJoinMapping(user_data, target.mapping_key,
                                           target.directory))
                return false;
              expected.push_back({std::move(path), std::move(target.sync_id),
                                  std::move(target.pending)});
            }
            if ((!expected.empty() && !VerifyAllPairedJoinPrefs(expected)) ||
                journal.empty() ||
                (require_resume && !VerifyPairedJoinResume(owner_path)) ||
                attempt->retired())
              return false;
            // Secondary stages are durable, but the plan remains until the
            // keyed primary has also been staged and verified.
            return true;
          }, owner->GetPath(), manager->user_data_dir(), multi_pipe_journal_,
          multi_pipe_requires_restart_, std::move(staged_copy),
          multi_pipe_retirement_);
      auto [done, refused] = base::SplitOnceCallback(base::BindOnce(
          &WelcomeMessageHandler::FinishDurablePairedJoin,
          weak_factory_.GetWeakPtr(), document, std::move(callback_id)));
      if (!base::ThreadPool::PostTaskAndReplyWithResult(
              FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives(),
                          base::TaskPriority::USER_VISIBLE},
              std::move(work), std::move(done))) {
        std::move(refused).Run(false);
      }
      return;
    }
    auto& [pipe, offer] = enrolled[next];
    bool shared_local_target = paired_offer_ &&
                               SamePairedLocalSet(offer, *paired_offer_);
    for (size_t previous = 0; previous < next && !shared_local_target; ++previous)
      shared_local_target = SamePairedLocalSet(offer, enrolled[previous].second);
    if (shared_local_target) {
      const auto live_pipes = edge::GetLiveSyncPipeAccesses();
      const bool live = std::ranges::any_of(live_pipes, [&](const auto& current) {
        return current.owner_profile_path == owner->GetPath() &&
               SamePairedAccess(pipe, current);
      });
      if (!live) {
        paired_offer_pending_ = false;
        ReplyError(callback_id, "wrong_sign_in_set", "The paired sign-in set changed.");
        return;
      }
      // Each Workspace retained its own confirmed remote receipt. The local
      // profile belongs to the shared principal, set and sync profile.
      SettleNextSecondaryJoinSet(document, std::move(callback_id),
                                 std::move(enrolled), next + 1);
      return;
    }
    auto scoped = ResolvePairedBookmarkTarget(*owner, offer, pipe);
    if (!scoped || pipe.workspace == paired_offer_access_->workspace) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "wrong_sign_in_set",
                 "Open this workspace on this Mac, then check the sync offer again.");
      return;
    }
    auto* manager =
        g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_unavailable",
                 "The sign-in set could not be opened.");
      return;
    }
    const auto path = manager->user_data_dir().Append(
        base::FilePath::FromUTF8Unsafe(scoped->directory));
    manager->LoadProfileByPath(
        path, /*incognito=*/false,
        base::BindOnce(&WelcomeMessageHandler::FinishSecondaryJoinSet,
                       weak_factory_.GetWeakPtr(), document,
                       std::move(callback_id), std::move(enrolled), next,
                       std::move(*scoped)));
  }

  void FinishSecondaryJoinSet(
      content::WeakDocumentPtr document,
      base::Value callback_id,
      std::vector<PairedWorkspaceEnrollment> enrolled,
      size_t next,
      PairedBookmarkTarget scoped,
      Profile* target) {
    auto* contents = web_ui()->GetWebContents();
    auto* owner = contents
                      ? Profile::FromBrowserContext(contents->GetBrowserContext())
                      : nullptr;
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(),
                              contents) ||
        !owner || !target || !IsRegularProfile(target) ||
        next >= enrolled.size() || !paired_offer_access_ ||
        target->GetPath().BaseName().AsUTF8Unsafe() != scoped.directory ||
        !IsCurrentPairedOffer(*owner, paired_offer_id_) ||
        (multi_pipe_retirement_ && multi_pipe_retirement_->retired())) {
      paired_offer_pending_ = false;
      if (IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents))
        ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for its pairing. Try again.");
      return;
    }
    const auto& current_entry = enrolled[next];
    const auto live_pipes = edge::GetLiveSyncPipeAccesses();
    const bool live_secondary =
        current_entry.first.workspace != paired_offer_access_->workspace &&
        current_entry.first.owner_profile_path == owner->GetPath() &&
        std::ranges::any_of(live_pipes, [&](const auto& live) {
          return live.owner_profile_path == owner->GetPath() &&
                 SamePairedAccess(current_entry.first, live);
        });
    const auto current_scoped = live_secondary
        ? ResolvePairedBookmarkTarget(*owner, current_entry.second,
                                     current_entry.first)
        : std::nullopt;
    if (!current_scoped || current_scoped->mapping_key != scoped.mapping_key ||
        current_scoped->sync_id != scoped.sync_id ||
        current_scoped->pending != scoped.pending) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "wrong_sign_in_set",
                 "The local sign-in set changed.");
      return;
    }
    const auto* binding = current_entry.second.FindDict("binding");
    const auto* set = binding ? binding->FindString("sign_in_set") : nullptr;
    const auto mode = set ? pending_join_modes_.FindBool(*set) : std::nullopt;
    const auto verified_key = JoinVerifiedKeyForOffer(current_entry.second);
    if (!mode || (*mode && !verified_key)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "wrong_code", "Verify the sync code again to continue.");
      return;
    }
    auto restart_required =
        StageJoinFinishPrefs(*owner, *target, scoped);
    if (!restart_required) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_already_configured",
                 "This sign-in set already has a sync configuration. Review it "
                 "in Settings.");
      return;
    }
    multi_pipe_requires_restart_ |= *restart_required;
    if (*mode) {
      const auto sync_id = scoped.sync_id;
      auto reply = base::BindOnce(&WelcomeMessageHandler::SecondaryPlanKeyInstalled,
                         weak_factory_.GetWeakPtr(), document,
                         std::move(callback_id), std::move(enrolled), next,
                         std::move(scoped), target->GetWeakPtr());
      if (target->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).empty())
        sync::VerifyInstalledPairedSyncKey(*target, sync_id, *verified_key, std::move(reply));
      else
        sync::InstallVerifiedPairedSyncKey(*target, sync_id, *verified_key, std::move(reply));
      return;
    }
    SecondaryPlanKeyInstalled(document, std::move(callback_id), std::move(enrolled),
                              next, std::move(scoped), target->GetWeakPtr(), true);
  }

  void SecondaryPlanKeyInstalled(content::WeakDocumentPtr document,
                                 base::Value callback_id,
                                 std::vector<PairedWorkspaceEnrollment> enrolled,
                                 size_t next, PairedBookmarkTarget scoped,
                                 base::WeakPtr<Profile> target, bool installed) {
    auto* contents = web_ui()->GetWebContents();
    auto* owner = contents ? Profile::FromBrowserContext(contents->GetBrowserContext()) : nullptr;
    const auto pipes = edge::GetLiveSyncPipeAccesses();
    if (!installed || !target || !owner || next >= enrolled.size() ||
        !IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents) ||
        !IsCurrentPairedOffer(*owner, paired_offer_id_) ||
        std::ranges::none_of(pipes, [&](const auto& live) {
          return live.owner_profile_path == owner->GetPath() &&
                 SamePairedAccess(live, enrolled[next].first);
        })) {
      paired_offer_pending_ = false;
      if (IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents))
        ReplyError(callback_id, "sync_unavailable", "The sign-in set could not be staged.");
      return;
    }
    const auto target_path = target->GetPath();
    target->GetPrefs()->CommitPendingWrite(base::BindOnce(
        &WelcomeMessageHandler::SecondaryTargetPrefsCommitted,
        weak_factory_.GetWeakPtr(), document, std::move(callback_id),
        std::move(enrolled), next, std::move(scoped), target_path));
  }

  void SecondaryTargetPrefsCommitted(
      content::WeakDocumentPtr document, base::Value callback_id,
      std::vector<PairedWorkspaceEnrollment> enrolled, size_t next,
      PairedBookmarkTarget scoped, base::FilePath target_path) {
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents))
      return;
    auto* owner = Profile::FromBrowserContext(contents->GetBrowserContext());
    if (!owner || !IsCurrentPairedOffer(*owner, paired_offer_id_)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for its pairing. Try again.");
      return;
    }
    owner->GetPrefs()->CommitPendingWrite(base::BindOnce(
        &WelcomeMessageHandler::SecondaryOwnerPrefsCommitted,
        weak_factory_.GetWeakPtr(), document, std::move(callback_id),
        std::move(enrolled), next, std::move(scoped), std::move(target_path)));
  }

  void SecondaryOwnerPrefsCommitted(
      content::WeakDocumentPtr document, base::Value callback_id,
      std::vector<PairedWorkspaceEnrollment> enrolled, size_t next,
      PairedBookmarkTarget scoped, base::FilePath target_path) {
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), web_ui()->GetWebContents()))
      return;
    if (!g_browser_process || !g_browser_process->local_state()) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for local state. Try again.");
      return;
    }
    g_browser_process->local_state()->CommitPendingWrite(base::BindOnce(
        &WelcomeMessageHandler::VerifySecondaryPrefs,
        weak_factory_.GetWeakPtr(), document, std::move(callback_id),
        std::move(enrolled), next, std::move(scoped), std::move(target_path)));
  }

  void VerifySecondaryPrefs(
      content::WeakDocumentPtr document, base::Value callback_id,
      std::vector<PairedWorkspaceEnrollment> enrolled, size_t next,
      PairedBookmarkTarget scoped, base::FilePath target_path) {
    auto work = base::BindOnce(&VerifyPairedJoinPrefs, target_path,
                               scoped.sync_id, scoped.pending.Clone());
    auto [done, refused] = base::SplitOnceCallback(base::BindOnce(
        &WelcomeMessageHandler::OnSecondaryPrefsVerified,
        weak_factory_.GetWeakPtr(), document, std::move(callback_id),
        std::move(enrolled), next, std::move(scoped), std::move(target_path)));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives(),
                        base::TaskPriority::USER_VISIBLE},
            std::move(work), std::move(done))) {
      std::move(refused).Run(false);
    }
  }

  void OnSecondaryPrefsVerified(
      content::WeakDocumentPtr document, base::Value callback_id,
      std::vector<PairedWorkspaceEnrollment> enrolled, size_t next,
      PairedBookmarkTarget scoped, base::FilePath target_path, bool verified) {
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(),
                              web_ui()->GetWebContents()))
      return;
    if (!verified) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown",
                 "The join is waiting for local confirmation.");
      return;
    }
    multi_pipe_staged_.emplace_back(std::move(target_path), std::move(scoped));
    SettleNextSecondaryJoinSet(document, std::move(callback_id),
                               std::move(enrolled), next + 1);
  }

  void FinishDurablePairedJoin(content::WeakDocumentPtr document,
                               base::Value callback_id, bool cleared) {
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(),
                              web_ui()->GetWebContents()))
      return;
    if (!cleared) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown",
                 "The join is waiting for local confirmation.");
      return;
    }
    // Keep the selected plan locked while primary staging and verification
    // continue asynchronously; the journal is still present.
    paired_offer_pending_ = true;
    FinishPrimaryJoinSet(document, std::move(callback_id));
  }

  // Stages the exact pipe route and pending join on |target|. Returns
  // nullopt on a conflicting sync configuration, otherwise whether a
  // relaunch is needed to activate the route.
  std::optional<bool> StageJoinFinishPrefs(
      Profile& owner,
      Profile& target,
      const PairedBookmarkTarget& scoped) {
    auto& prefs = *target.GetPrefs();
    const auto desired = sync::ReadSyncSettings(prefs);
    const auto& pending = prefs.GetDict(sync::kPairedBookmarkJoinPref);
    auto same_pipe = [&](const std::optional<sync::SyncSettings>& settings) {
      return settings && settings->route == sync::SyncRoute::kPipe &&
             settings->sync_profile_id == scoped.sync_id;
    };
    const auto active = sync::ActiveSyncSettings(target);
    const auto completed_id = BookmarkAttemptForTarget(scoped.pending, scoped.sync_id);
    const auto& completed = prefs.GetDict(sync::kCompletedPairedBookmarkJoinPref);
    const auto* completed_pending = completed.FindDict("pending");
    const auto* recorded_id = completed.FindString("attempt");
    auto* bookmarks = pending.empty() && completed_id && completed_pending &&
                              recorded_id
                          ? LocalOrSyncableBookmarkSyncServiceFactory::GetForProfile(&target)
                          : nullptr;
    const bool can_resume_completed =
        pending.empty() && completed_id && completed_pending && recorded_id &&
        *completed_pending == scoped.pending && *recorded_id == *completed_id &&
        bookmarks && bookmarks->HasCompletedJoinAttempt(*completed_id);
    if (prefs.IsManagedPreference(syncer::prefs::kEnableLocalSyncBackend) ||
        (!pending.empty() && pending != scoped.pending) ||
        (pending.empty() && !can_resume_completed &&
         (desired || active ||
          prefs.GetBoolean(syncer::prefs::kEnableLocalSyncBackend))) ||
        (desired && !same_pipe(desired)) || (active && !same_pipe(active))) {
      return std::nullopt;
    }
    bool restart_required = false;
    if (pending.empty() && !can_resume_completed) {
      if (scoped.personal && !g_browser_process->local_state()
                                  ->GetDict(prefs::kMagicanWorkspaceProfiles)
                                  .contains(scoped.mapping_key)) {
        ScopedDictPrefUpdate mappings(g_browser_process->local_state(),
                                      prefs::kMagicanWorkspaceProfiles);
        mappings->Set(scoped.mapping_key, scoped.directory);
      }
      prefs.SetDict(sync::kPairedBookmarkJoinPref, scoped.pending.Clone());
    }
    auto pipe_scope = scoped.pending.Clone();
    pipe_scope.Set("owner", owner.GetPath().AsUTF8Unsafe());
    prefs.SetDict(sync::kSyncPipeScopePref, std::move(pipe_scope));
    const auto scope_matches = [&](const sync::SyncSettings& settings) {
      const auto& value = settings.pipe_scope;
      const auto* workspace = scoped.pending.FindString("workspace");
      const auto* principal = scoped.pending.FindString("principal");
      const auto* origin = scoped.pending.FindString("origin");
      const auto* device = scoped.pending.FindString("device");
      const auto* server = scoped.pending.FindString("server");
      const auto* peer = scoped.pending.FindString("peer");
      return value && principal && origin && workspace && device && server && peer &&
             value->owner == owner.GetPath().AsUTF8Unsafe() &&
             value->principal == *principal && value->origin == *origin &&
             value->workspace == *workspace && value->device == *device &&
             value->server == *server && value->peer == *peer;
    };
    if (!same_pipe(active) || !scope_matches(*active)) {
      if (!same_pipe(desired)) {
        prefs.ClearPref(syncer::prefs::kMagicanSyncExtensions);
        prefs.ClearPref(syncer::prefs::kMagicanExtensionCatalogInventory);
      }
      prefs.SetString(sync::kSyncProfileIdPref, scoped.sync_id);
      prefs.SetString(sync::kSyncRoutePref, sync::kRoutePipe);
      prefs.SetBoolean(syncer::prefs::kEnableLocalSyncBackend, true);
      restart_required = true;
    }
    if (restart_required) {
      owner.GetPrefs()->SetBoolean(sync::kResumePairedBookmarkJoinPref, true);
    }
    return restart_required;
  }

  void FinishPrimaryJoinSet(content::WeakDocumentPtr document,
                            base::Value callback_id) {
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(),
                              contents)) {
      return;
    }
    auto& profile =
        *Profile::FromBrowserContext(contents->GetBrowserContext());
    if (multi_pipe_journal_.empty() || !multi_pipe_retirement_ ||
        multi_pipe_retirement_->retired() ||
        !IsCurrentPairedOffer(profile, paired_offer_id_)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown",
                 "The join is waiting for its pairing. Try again.");
      return;
    }
    auto scoped = ResolvePairedBookmarkTarget(profile, *paired_offer_,
                                              *paired_offer_access_);
    const auto join_key = JoinVerifiedKeyForOffer(*paired_offer_);
    if (!scoped) {
      // A new Mac has no local mapping for a non-Personal set: create the
      // set from the offer (designs/profile.html §7) and continue the join
      // on the fresh profile.
      if (FreshJoinSetCreatable(profile, *paired_offer_)) {
        CreateFreshJoinSet(document, callback_id.Clone(), join_key,
                           *paired_offer_);
        return;
      }
      ReplyError(
          callback_id, "wrong_sign_in_set",
          "Open this workspace on this Mac, then check the sync offer again.");
      return;
    }
    ContinueJoinEnrollment(document, callback_id.Clone(), std::move(*scoped),
                           join_key);
  }

  // The primary can settle only after the journaled membership plan.
  void ContinueJoinEnrollment(content::WeakDocumentPtr document,
                              base::Value callback_id,
                              PairedBookmarkTarget scoped,
                              std::optional<sync::SyncKey> join_key) {
    if (multi_pipe_journal_.empty()) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown",
                 "The join is waiting for its pairing. Try again.");
      return;
    }
    if (pending_join_requires_code_ && !join_key) {
      ReplyError(callback_id, "wrong_code", "Verify the sync code again to continue.");
      return;
    }
    // The keyed primary receipt is already part of the retained plan.
    LoadJoinFinishTarget(document, std::move(callback_id), std::move(scoped),
                         std::move(join_key));
  }

  // Creates the local profile for the offer's non-Personal sign-in set and
  // records the mapping before any enrollment reads it, following the
  // workspace switcher's StoreNewSignInProfile.
  void CreateFreshJoinSet(content::WeakDocumentPtr document,
                          base::Value callback_id,
                          std::optional<sync::SyncKey> join_key,
                          const base::DictValue& offer) {
    const auto* principal = offer.FindString("principal");
    const auto* binding = offer.FindDict("binding");
    const auto* set = binding ? binding->FindString("sign_in_set") : nullptr;
    auto* manager =
        g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager || !principal || !set) {
      ReplyError(callback_id, "wrong_sign_in_set",
                 "The local sign-in set could not be created.");
      return;
    }
    const auto key = *principal + "/" + *set;
    const auto path = manager->GenerateNextProfileDirectoryPath();
    manager->CreateProfileAsync(
        path,
        base::BindOnce(&WelcomeMessageHandler::FinishCreateFreshJoinSet,
                       weak_factory_.GetWeakPtr(), document,
                       std::move(callback_id), std::move(join_key), key, path));
  }

  void FinishCreateFreshJoinSet(content::WeakDocumentPtr document,
                                base::Value callback_id,
                                std::optional<sync::SyncKey> join_key,
                                std::string key,
                                base::FilePath path,
                                Profile* profile) {
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents)) {
      return;
    }
    auto* owner = Profile::FromBrowserContext(contents->GetBrowserContext());
    auto* manager =
        g_browser_process ? g_browser_process->profile_manager() : nullptr;
    auto* local_state =
        g_browser_process ? g_browser_process->local_state() : nullptr;
    const auto directory = path.BaseName().AsUTF8Unsafe();
    auto* entry = manager ? manager->GetProfileAttributesStorage()
                                .GetProfileAttributesWithPath(path)
                          : nullptr;
    if (!manager || !local_state || !profile || !profile->IsRegularProfile() ||
        profile->GetPath() != path || !entry || entry->IsSigninRequired() ||
        !IsCurrentPairedOffer(*owner, paired_offer_id_)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "wrong_sign_in_set",
                 "The local sign-in set could not be created.");
      return;
    }
    const auto& mappings =
        local_state->GetDict(prefs::kMagicanWorkspaceProfiles);
    if (mappings.contains(key) ||
        std::ranges::any_of(mappings, [&](const auto& mapping) {
          return mapping.second.is_string() &&
                 mapping.second.GetString() == directory;
        })) {
      ReplyError(callback_id, "wrong_sign_in_set",
                 "The local sign-in set could not be created.");
      return;
    }
    entry->SetIsMagicanSignInSet();
    {
      ScopedDictPrefUpdate update(local_state,
                                  prefs::kMagicanWorkspaceProfiles);
      update->Set(key, directory);
      // The resolver requires the personal mapping for a non-Personal set;
      // this Mac's own profile is its personal set.
      const auto personal_key = key.substr(0, key.rfind('/')) + "/personal";
      if (!update->contains(personal_key)) {
        update->Set(personal_key, owner->GetPath().BaseName().AsUTF8Unsafe());
      }
    }
    local_state->CommitPendingWrite(
        base::BindOnce(&WelcomeMessageHandler::ContinueJoinAfterFreshSet,
                       weak_factory_.GetWeakPtr(), document,
                       std::move(callback_id), std::move(join_key)));
  }

  void ContinueJoinAfterFreshSet(content::WeakDocumentPtr document,
                                 base::Value callback_id,
                                 std::optional<sync::SyncKey> join_key) {
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents)) {
      return;
    }
    auto* owner = Profile::FromBrowserContext(contents->GetBrowserContext());
    auto scoped = paired_offer_ && paired_offer_access_
                      ? ResolvePairedBookmarkTarget(*owner, *paired_offer_,
                                                    *paired_offer_access_)
                      : std::nullopt;
    if (!scoped || !IsCurrentPairedOffer(*owner, paired_offer_id_)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "wrong_sign_in_set",
                 "The local sign-in set changed.");
      return;
    }
    ContinueJoinEnrollment(document, std::move(callback_id), std::move(*scoped),
                           std::move(join_key));
  }

  void LoadJoinFinishTarget(content::WeakDocumentPtr document,
                            base::Value callback_id,
                            PairedBookmarkTarget scoped,
                            std::optional<sync::SyncKey> join_key) {
    auto* manager =
        g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager) {
      ReplyError(callback_id, "sync_unavailable",
                 "The sign-in set could not be opened.");
      return;
    }
    // Materialize the path before moving `scoped` into the callback:
    // argument evaluation order is unspecified, and reading the moved-from
    // struct would load the wrong directory.
    const auto path = manager->user_data_dir().Append(
        base::FilePath::FromUTF8Unsafe(scoped.directory));
    manager->LoadProfileByPath(
        path, /*incognito=*/false,
        base::BindOnce(&WelcomeMessageHandler::EnrollJoinFinish,
                       weak_factory_.GetWeakPtr(), std::move(document),
                       std::move(callback_id), std::move(scoped),
                       std::move(join_key)));
  }

  void EnrollJoinFinish(content::WeakDocumentPtr document,
                        base::Value callback_id,
                        PairedBookmarkTarget scoped,
                        std::optional<sync::SyncKey> join_key,
                        Profile* target) {
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents)) {
      return;
    }
    auto* owner = Profile::FromBrowserContext(contents->GetBrowserContext());
    if (!owner || !target || !IsRegularProfile(target) ||
        target->GetPath().BaseName().AsUTF8Unsafe() != scoped.directory ||
        !IsCurrentPairedOffer(*owner, paired_offer_id_)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "wrong_sign_in_set",
                 "The local sign-in set changed.");
      return;
    }

    const auto restart_required =
        StageJoinFinishPrefs(*owner, *target, scoped);
    if (!restart_required) {
      ReplyError(callback_id, "sync_already_configured",
                 "This sign-in set already has a sync configuration. Review it "
                 "in Settings.");
      return;
    }
    if (!multi_pipe_journal_.empty()) {
      if (pending_join_requires_code_ && !join_key) {
        ReplyError(callback_id, "wrong_code", "Verify the sync code again to continue.");
        return;
      }
      if (join_key) {
        const auto sync_id = scoped.sync_id;
        auto reply = base::BindOnce(&WelcomeMessageHandler::PrimaryPlanKeyInstalled,
                           weak_factory_.GetWeakPtr(), document,
                           std::move(callback_id), target->GetWeakPtr(),
                           std::move(scoped), *restart_required, true);
        if (target->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).empty())
          sync::VerifyInstalledPairedSyncKey(*target, sync_id, *join_key, std::move(reply));
        else
          sync::InstallVerifiedPairedSyncKey(*target, sync_id, *join_key, std::move(reply));
      } else {
        PrimaryPlanKeyInstalled(document, std::move(callback_id),
                                target->GetWeakPtr(), std::move(scoped),
                                *restart_required, false, true);
      }
      return;
    }
    if (*restart_required) {
      if (join_key) {
        // Install the authorized key before the relaunch: the resume pref
        // reopens Welcome but cannot restore a verified result that lived
        // only in memory, and the pending-join pref keeps the user types
        // off until the key decrypts (magican_sync_passphrase.cc).
        InstallJoinFinishKey(std::move(callback_id), document,
                             target->GetWeakPtr(), scoped.pending.Clone(),
                             scoped.sync_id, *join_key, /*restart=*/true);
        return;
      }
      ResolveJavascriptCallback(
          callback_id,
          base::DictValue().Set("ok", true).Set("value", "restart_required"));
      chrome::AttemptRestart();
      return;
    }
    // A resumed finish can reach here only with the enrolled route already
    // active (a restart handled above). A retained verified key still
    // installs and settles directly. The verified code-free finish also
    // completes here, but only at the exact staged join: membership for this
    // offer's binding was re-verified in this very call (the
    // ContinueJoinEnrollment admission above) and the active route is the
    // staged pipe this handler's earlier call enrolled. The passphrase glue
    // keeps the encrypted sync types off without a key, so there is no
    // encrypted settlement to prove; anything else (no staged record, a
    // drifted one, a different or inactive route) cannot be proven settled
    // and stays the retryable refusal below.
    if (join_key) {
      InstallJoinFinishKey(std::move(callback_id), document,
                           target->GetWeakPtr(), scoped.pending.Clone(),
                           scoped.sync_id, *join_key, /*restart=*/false);
      return;
    }
    const auto& pending = target->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref);
    const auto active = sync::ActiveSyncSettings(*target);
    if (pending == scoped.pending && active &&
        active->route == sync::SyncRoute::kPipe &&
        active->sync_profile_id == scoped.sync_id) {
      ResolveJavascriptCallback(
          callback_id,
          base::DictValue().Set("ok", true).Set("value", "applied"));
      return;
    }
    ReplyError(callback_id, "sync_unavailable",
               "The join could not be verified. Reopen the sync offer and try "
               "again.");
    return;
  }

  void PrimaryPlanKeyInstalled(content::WeakDocumentPtr document,
                               base::Value callback_id,
                               base::WeakPtr<Profile> target,
                               PairedBookmarkTarget scoped,
                               bool restart, bool had_key, bool installed) {
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(),
                              web_ui()->GetWebContents()))
      return;
    if (!installed || !target) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_unavailable", "The primary join could not be staged.");
      return;
    }
    target->GetPrefs()->CommitPendingWrite(base::BindOnce(
        &WelcomeMessageHandler::PrimaryTargetPrefsCommitted,
        weak_factory_.GetWeakPtr(), document, std::move(callback_id),
        std::move(target), std::move(scoped), restart, had_key));
  }

  void PrimaryTargetPrefsCommitted(content::WeakDocumentPtr document,
                                   base::Value callback_id,
                                   base::WeakPtr<Profile> target,
                                   PairedBookmarkTarget scoped,
                                   bool restart, bool had_key) {
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents))
      return;
    auto* owner = Profile::FromBrowserContext(contents->GetBrowserContext());
    if (!target || !owner || !IsCurrentPairedOffer(*owner, paired_offer_id_)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for its pairing. Try again.");
      return;
    }
    owner->GetPrefs()->CommitPendingWrite(base::BindOnce(
        &WelcomeMessageHandler::PrimaryOwnerPrefsCommitted,
        weak_factory_.GetWeakPtr(), document, std::move(callback_id),
        std::move(target), std::move(scoped), restart, had_key));
  }

  void PrimaryOwnerPrefsCommitted(content::WeakDocumentPtr document,
                                  base::Value callback_id,
                                  base::WeakPtr<Profile> target,
                                  PairedBookmarkTarget scoped,
                                  bool restart, bool had_key) {
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), web_ui()->GetWebContents()))
      return;
    if (!target || !g_browser_process || !g_browser_process->local_state()) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for local state. Try again.");
      return;
    }
    g_browser_process->local_state()->CommitPendingWrite(base::BindOnce(
        &WelcomeMessageHandler::VerifyPrimaryPlan,
        weak_factory_.GetWeakPtr(), document, std::move(callback_id),
        std::move(target), std::move(scoped), restart, had_key));
  }

  void VerifyPrimaryPlan(content::WeakDocumentPtr document,
                         base::Value callback_id,
                         base::WeakPtr<Profile> target,
                         PairedBookmarkTarget scoped,
                         bool restart, bool had_key) {
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents))
      return;
    auto* owner = Profile::FromBrowserContext(contents->GetBrowserContext());
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!target || !owner || !manager || multi_pipe_journal_.empty() ||
        !IsCurrentPairedOffer(*owner, paired_offer_id_)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for its pairing. Try again.");
      return;
    }
    std::vector<std::pair<base::FilePath, PairedBookmarkTarget>> staged;
    for (const auto& [path, value] : multi_pipe_staged_) {
      staged.emplace_back(path, PairedBookmarkTarget{
          value.sync_id, value.mapping_key, value.directory, value.personal,
          value.pending.Clone()});
    }
    staged.emplace_back(target->GetPath(), PairedBookmarkTarget{
        scoped.sync_id, scoped.mapping_key, scoped.directory, scoped.personal,
        scoped.pending.Clone()});
    multi_pipe_final_targets_.clear();
    for (const auto& [path, value] : staged) {
      multi_pipe_final_targets_.emplace_back(path, PairedBookmarkTarget{
          value.sync_id, value.mapping_key, value.directory, value.personal,
          value.pending.Clone()});
    }
    const bool has_verified_set = std::ranges::any_of(
        pending_join_modes_, [](const auto& entry) {
          return entry.second.is_bool() && entry.second.GetBool();
        });
    const bool plan_restart =
        PairedJoinNeedsRestart(multi_pipe_requires_restart_, restart);
    if (!plan_restart && !has_verified_set) {
      // Do not clear the only recovery record and then discover that one of
      // the staged local sets is still using a different or inactive route.
      // Every local target must have its own exact active scope and live
      // worker-captured lease before the code-free plan can complete.
      const auto live = edge::GetLiveSyncPipeAccesses();
      for (const auto& [path, value] : staged) {
        auto* profile = manager->GetProfileByPath(path);
        const auto active = profile ? sync::ActiveSyncSettings(*profile)
                                    : std::nullopt;
        const auto* workspace = value.pending.FindString("workspace");
        const auto* principal = value.pending.FindString("principal");
        const auto* origin = value.pending.FindString("origin");
        const auto* device = value.pending.FindString("device");
        const auto* server = value.pending.FindString("server");
        const auto* peer = value.pending.FindString("peer");
        if (!profile || !active || !active->pipe_scope || !workspace || !principal || !origin ||
            !device || !server || !peer ||
            active->route != sync::SyncRoute::kPipe ||
            active->sync_profile_id != value.sync_id ||
            active->pipe_scope->owner != owner->GetPath().AsUTF8Unsafe() ||
            active->pipe_scope->principal != *principal ||
            active->pipe_scope->origin != *origin ||
            active->pipe_scope->workspace != *workspace ||
            active->pipe_scope->device != *device ||
            active->pipe_scope->server != *server ||
            active->pipe_scope->peer != *peer ||
            profile->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref) !=
                value.pending ||
            std::ranges::none_of(multi_pipe_receipt_accesses_,
                                 [&](const auto& captured) {
              return captured.workspace == *workspace &&
                     captured.owner_profile_path == owner->GetPath() &&
                     std::ranges::any_of(live, [&](const auto& current) {
                       return current.owner_profile_path == owner->GetPath() &&
                              SamePairedAccess(captured, current);
                     });
            })) {
          paired_offer_pending_ = false;
          ReplyError(callback_id, "sync_outcome_unknown",
                     "The join is waiting for its sign-in set routes.");
          return;
        }
      }
    }
    auto work = base::BindOnce(
        [](base::FilePath owner_path, base::FilePath user_data,
           std::string journal, bool require_resume, bool hold_for_bookmarks,
           std::vector<std::pair<base::FilePath, PairedBookmarkTarget>> staged,
           std::vector<edge::EdgeSyncPipeAccess> captured,
           base::ListValue selection, base::DictValue primary,
           scoped_refptr<PairedJoinAttempt> attempt) {
          auto receipt_check = ReconcilePairedJoinJournal(
              owner_path, captured, selection, primary, true, attempt,
              /*allow_replay=*/false);
          if (!receipt_check || receipt_check->first != journal)
            return false;
          std::vector<PairedJoinPrefExpectation> expected;
          for (auto& [path, value] : staged) {
            if (!VerifyPairedJoinMapping(user_data, value.mapping_key, value.directory))
              return false;
            expected.push_back({std::move(path), std::move(value.sync_id),
                                std::move(value.pending)});
          }
          if (!VerifyAllPairedJoinPrefs(expected) ||
              (require_resume && !VerifyPairedJoinResume(owner_path)) ||
              attempt->retired())
            return false;
          // Across a required relaunch keep the original plan so the next
          // Welcome can account for every selected set before clearing it.
          return require_resume || hold_for_bookmarks ||
                 CompletePairedJoinJournal(
                     owner_path, journal,
                     base::BindRepeating(&PairedJoinAttempt::CommitIfCurrent, attempt));
        }, owner->GetPath(), manager->user_data_dir(), multi_pipe_journal_,
        multi_pipe_requires_restart_ || restart, has_verified_set, std::move(staged),
        multi_pipe_receipt_accesses_, pending_join_selection_.Clone(),
        paired_offer_->Clone(), multi_pipe_retirement_);
    auto [done, refused] = base::SplitOnceCallback(base::BindOnce(
        &WelcomeMessageHandler::FinishPrimaryPlan,
        weak_factory_.GetWeakPtr(), document, std::move(callback_id),
        std::move(target), std::move(scoped), plan_restart, had_key));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives(),
                        base::TaskPriority::USER_VISIBLE},
            std::move(work), std::move(done)))
      std::move(refused).Run(false);
  }

  void FinishPrimaryPlan(content::WeakDocumentPtr document,
                         base::Value callback_id, base::WeakPtr<Profile> target,
                         PairedBookmarkTarget scoped, bool restart,
                         bool had_key, bool cleared) {
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(),
                              web_ui()->GetWebContents()))
      return;
    if (!cleared || !target) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for local confirmation.");
      return;
    }
    auto* owner = Profile::FromBrowserContext(web_ui()->GetWebContents()->GetBrowserContext());
    if (!owner || !multi_pipe_retirement_ || multi_pipe_retirement_->retired() ||
        !IsCurrentPairedOffer(*owner, paired_offer_id_)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for its pairing. Try again.");
      return;
    }
    const bool has_verified_set = std::ranges::any_of(
        pending_join_modes_, [](const auto& entry) {
          return entry.second.is_bool() && entry.second.GetBool();
        });
    if (!restart && !has_verified_set && !FinalPlanSnapshotCurrent(document)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for final confirmation. Try again.");
      return;
    }
    if (!restart && !has_verified_set) {
      multi_pipe_journal_.clear();
      auto* owner = Profile::FromBrowserContext(web_ui()->GetWebContents()->GetBrowserContext());
      owner->GetPrefs()->ClearPref(sync::kResumePairedJoinPlanPref);
      owner->GetPrefs()->CommitPendingWrite();
    }
    paired_offer_pending_ = has_verified_set && !restart;
    if (restart) {
      if (multi_pipe_retirement_->retired() ||
          !IsCurrentPairedOffer(*owner, paired_offer_id_)) {
        paired_offer_pending_ = false;
        ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for its pairing. Try again.");
        return;
      }
      ResolveJavascriptCallback(callback_id,
          base::DictValue().Set("ok", true).Set("value", "restart_required"));
      chrome::AttemptRestart();
      return;
    }
    if (has_verified_set) {
      multi_pipe_settlements_.clear();
      for (const auto& [path, value] : multi_pipe_staged_) {
        const auto* binding = value.pending.FindDict("binding");
        const auto* set = binding ? binding->FindString("sign_in_set") : nullptr;
        if (set && pending_join_modes_.FindBool(*set).value_or(false)) {
          multi_pipe_settlements_.emplace_back(path, PairedBookmarkTarget{
              value.sync_id, value.mapping_key, value.directory, value.personal,
              value.pending.Clone()});
        }
      }
      const auto* binding = scoped.pending.FindDict("binding");
      const auto* set = binding ? binding->FindString("sign_in_set") : nullptr;
      if (set && pending_join_modes_.FindBool(*set).value_or(false)) {
        multi_pipe_settlements_.emplace_back(target->GetPath(),
                                             std::move(scoped));
      }
      multi_pipe_settlement_index_ = 0;
      StartNextPlanSettlement(document, std::move(callback_id));
      return;
    }
    const auto active = sync::ActiveSyncSettings(*target);
    if (target->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref) == scoped.pending &&
        active && active->route == sync::SyncRoute::kPipe &&
        active->sync_profile_id == scoped.sync_id &&
        !multi_pipe_retirement_->retired() &&
        IsCurrentPairedOffer(*owner, paired_offer_id_)) {
      ResolveJavascriptCallback(callback_id,
          base::DictValue().Set("ok", true).Set("value", "applied"));
      return;
    }
    ReplyError(callback_id, "sync_unavailable", "The join could not be verified.");
  }

  void StartNextPlanSettlement(content::WeakDocumentPtr document,
                               base::Value callback_id) {
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager || multi_pipe_settlement_index_ >= multi_pipe_settlements_.size()) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown",
                 "The sign-in sets are waiting for bookmark confirmation.");
      return;
    }
    auto& [path, scoped] = multi_pipe_settlements_[multi_pipe_settlement_index_];
    auto* target = manager->GetProfileByPath(path);
    if (!target || !PairedBookmarkScopeCurrent(document, paired_offer_id_,
                                                *target, scoped.pending,
                                                /*allow_completed=*/true)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown",
                 "The sign-in set route changed before bookmark confirmation.");
      return;
    }
    FinishJoinFinishKey(std::move(callback_id), document, target->GetWeakPtr(),
                        scoped.pending.Clone(), scoped.sync_id,
                        /*restart=*/false, /*installed=*/true);
  }

  void InstallJoinFinishKey(base::Value callback_id,
                            content::WeakDocumentPtr document,
                            base::WeakPtr<Profile> target,
                            base::DictValue expected,
                            std::string sync_id,
                            const sync::SyncKey& key,
                            bool restart) {
    auto* profile = target.get();
    if (!profile) {
      ReplyError(callback_id, "sync_unavailable",
                 "The sync key could not be installed.");
      return;
    }
    sync::InstallVerifiedPairedSyncKey(
        *profile, sync_id, key,
        base::BindOnce(&WelcomeMessageHandler::FinishJoinFinishKey,
                       weak_factory_.GetWeakPtr(), std::move(callback_id),
                       document, std::move(target), std::move(expected),
                       std::move(sync_id), restart));
  }

  void FinishJoinFinishKey(base::Value callback_id,
                           content::WeakDocumentPtr document,
                           base::WeakPtr<Profile> target,
                           base::DictValue expected,
                           const std::string& sync_id,
                           bool restart,
                           bool installed) {
    if (!installed) {
      paired_offer_pending_ = false;
      // No restart on failure: the enrollment stays retryable.
      ReplyError(callback_id, "sync_unavailable",
                 "The sync key could not be installed.");
      return;
    }
    if (restart) {
      // The relaunch applies the enrolled route; the resume pref reopens
      // Welcome and the installed key settles the join after the restart.
      ResolveJavascriptCallback(
          callback_id,
          base::DictValue().Set("ok", true).Set("value", "restart_required"));
      chrome::AttemptRestart();
      return;
    }
    // Below here the reply must prove the exact staged join settled. A lost
    // target profile, a pending record that no longer matches what this
    // handler staged, or local bookmarks still held by the target all mean
    // the enrollment did not finish: each gets a typed retryable refusal,
    // never "applied".
    if (!target) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_unavailable",
                 "The sign-in set could not be opened.");
      return;
    }
    if (!PairedBookmarkScopeCurrent(document, paired_offer_id_, *target,
                                    expected, /*allow_completed=*/true)) {
      paired_offer_pending_ = false;
      // The staged record drifted while the key installed; the settlement
      // guard would refuse it, so the enrollment stays retryable instead.
      ReplyError(
          callback_id, "wrong_sign_in_set",
          "The staged join changed. Check the sync offer and try again.");
      return;
    }
    const auto attempt_id = BookmarkAttemptForTarget(expected, sync_id);
    if (!multi_pipe_journal_.empty() && !attempt_id) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown",
                 "The join is waiting for its bookmark receipt.");
      return;
    }
    auto* bookmark_service =
        LocalOrSyncableBookmarkSyncServiceFactory::GetForProfile(target.get());
    if (attempt_id && bookmark_service &&
        bookmark_service->HasCompletedJoinAttempt(*attempt_id)) {
      // The witness was encoded with this model's sync metadata. Flush the
      // model again before clearing the join journal: the witness may have
      // been observed in memory after a callback, rather than read from disk.
      staged_bookmark_profile_ = target;
      FinishJoinFinishSettle(document, std::move(callback_id),
                             sync::BookmarkJoinOutcome::kApplied);
      return;
    }
    const auto has_bookmarks = ProfileHasBookmarks(*target);
    if (!has_bookmarks) {
      paired_offer_pending_ = false;
      // The host cannot tell whether the set holds local bookmarks, so it
      // cannot choose between settling here and deferring to the bookmark
      // choice: keep the enrollment retryable instead of reporting a
      // settlement that may never run.
      ReplyError(callback_id, "bookmark_sets_unavailable",
                 "This Mac's bookmarks could not be checked.");
      return;
    }
    const auto* binding = expected.FindDict("binding");
    const auto* set = binding ? binding->FindString("sign_in_set") : nullptr;
    const auto* choice = set ? pending_bookmark_choices_.FindString(*set) : nullptr;
    if (*has_bookmarks && !choice) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "bookmark_choice_required",
                 "This Mac already has bookmarks in this sign-in set. Choose "
                 "keep or replace before finishing the join.");
      return;
    }
    // Report the set enabled only once the staged join this handler started
    // has settled. With no local bookmarks the keep settlement cannot lose
    // anything.
    SettleJoinFinish(document, std::move(callback_id), std::move(target),
                     std::move(expected), sync_id);
  }

  // Arms the pending join's settlement through the existing staged-merge
  // machinery and reports applied only when the merge settles.
  std::optional<std::string> BookmarkAttemptForTarget(
      const base::DictValue& expected, const std::string& sync_id) const {
    if (multi_pipe_journal_.empty())
      return std::nullopt;
    const auto plan = base::JSONReader::ReadDict(multi_pipe_journal_,
                                                  base::JSON_PARSE_RFC);
    const auto* rows = plan ? plan->FindList("attempts") : nullptr;
    const auto* workspace = expected.FindString("workspace");
    if (!rows || !workspace)
      return std::nullopt;
    for (const auto& row : *rows) {
      const auto* value = row.GetIfDict();
      const auto* row_workspace = value ? value->FindString("workspace") : nullptr;
      const auto* row_profile = value ? value->FindString("sync_profile") : nullptr;
      const auto* id = value ? value->FindString("attempt_id") : nullptr;
      const auto* binding = value ? value->FindDict("binding") : nullptr;
      if (row_workspace && *row_workspace == *workspace && row_profile &&
          *row_profile == sync_id && id && binding &&
          expected.FindDict("binding") &&
          *binding == *expected.FindDict("binding"))
        return *id;
    }
    return std::nullopt;
  }

  void SettleJoinFinish(content::WeakDocumentPtr document,
                        base::Value callback_id,
                        base::WeakPtr<Profile> target,
                        base::DictValue expected,
                        std::string sync_id) {
    if (!target) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_unavailable",
                 "The sign-in set could not be opened.");
      return;
    }
    auto guard = base::BindRepeating(
        [](base::WeakPtr<WelcomeMessageHandler> handler,
           content::WeakDocumentPtr document, base::WeakPtr<Profile> target,
           const base::DictValue& expected) {
          return handler && target &&
                 handler->PairedBookmarkScopeCurrent(
                     document, handler->paired_offer_id_, *target, expected);
        },
        paired_bookmark_weak_factory_.GetWeakPtr(), document, target,
        expected.Clone());
    paired_bookmark_deadline_.Start(
        FROM_HERE, base::Minutes(2),
        base::BindOnce(&WelcomeMessageHandler::FinishJoinFinishSettle,
                       paired_bookmark_weak_factory_.GetWeakPtr(), document,
                       callback_id.Clone(),
                       sync::BookmarkJoinOutcome::kUnavailable));
    const auto* binding = expected.FindDict("binding");
    const auto* set = binding ? binding->FindString("sign_in_set") : nullptr;
    const auto* saved_choice = set ? pending_bookmark_choices_.FindString(*set) : nullptr;
    const auto decision = saved_choice && *saved_choice == "replace"
                              ? sync::BookmarkJoinChoice::kReplace
                              : sync::BookmarkJoinChoice::kKeep;
    const auto attempt_id = BookmarkAttemptForTarget(expected, sync_id);
    if (!multi_pipe_journal_.empty() && !attempt_id) {
      paired_bookmark_deadline_.Stop();
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown",
                 "The join is waiting for its bookmark receipt.");
      return;
    }
    sync::StageBookmarkJoin(
        *target, std::move(sync_id), decision, std::move(guard),
        base::BindOnce(
            [](base::WeakPtr<WelcomeMessageHandler> handler,
               base::WeakPtr<Profile> target) {
              if (handler && target) {
                handler->staged_bookmark_profile_ = target;
                sync::AllowStagedBookmarkSync(*target, true);
              }
            },
            paired_bookmark_weak_factory_.GetWeakPtr(), target),
        base::BindOnce(&WelcomeMessageHandler::FinishJoinFinishSettle,
                       paired_bookmark_weak_factory_.GetWeakPtr(), document,
                       std::move(callback_id)),
        attempt_id.value_or(std::string()));
  }

  void FinishJoinFinishSettle(content::WeakDocumentPtr document,
                              base::Value callback_id,
                              sync::BookmarkJoinOutcome outcome) {
    paired_bookmark_deadline_.Stop();
    // A timed-out processor may report late. Only one result may advance the
    // plan, and no old guard may start a subsequent profile's sync.
    paired_bookmark_weak_factory_.InvalidateWeakPtrs();
    // The processor callback may be on its initial-merge stack.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(&WelcomeMessageHandler::FinishJoinSettlementOnUi,
                       weak_factory_.GetWeakPtr(), document,
                       std::move(callback_id), outcome));
  }

  void FinishJoinSettlementOnUi(content::WeakDocumentPtr document,
                                base::Value callback_id,
                                sync::BookmarkJoinOutcome outcome) {
    auto* contents = web_ui()->GetWebContents();
    if (outcome != sync::BookmarkJoinOutcome::kApplied || multi_pipe_journal_.empty()) {
      FinishPairedBookmarks(document, std::move(callback_id), outcome);
      return;
    }
    auto* target = staged_bookmark_profile_.get();
    auto* model = target ? BookmarkModelFactory::GetForBrowserContextIfExists(target) : nullptr;
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents))
      return;
    if (!target || !model) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown", "The bookmark model is unavailable. Try again.");
      return;
    }
    auto expected = multi_pipe_settlement_index_ < multi_pipe_settlements_.size()
        ? multi_pipe_settlements_[multi_pipe_settlement_index_].second.pending.Clone()
        : target->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).Clone();
    if (!PairedBookmarkScopeCurrent(document, paired_offer_id_, *target, expected,
                                    /*allow_completed=*/true)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for confirmation.");
      return;
    }
    paired_offer_pending_ = true;
    model->CommitUserBookmarkWrites(base::BindOnce(
        &WelcomeMessageHandler::FinishJoinBookmarkWrite, weak_factory_.GetWeakPtr(),
        document, std::move(callback_id), target->GetWeakPtr(), std::move(expected)));
  }

  void FinishJoinBookmarkWrite(content::WeakDocumentPtr document,
                               base::Value callback_id, base::WeakPtr<Profile> target,
                               base::DictValue expected, bool written) {
    auto* contents = web_ui()->GetWebContents();
    auto* owner = contents ? Profile::FromBrowserContext(contents->GetBrowserContext()) : nullptr;
    if (!written || !target || !owner || !paired_offer_ ||
        !PairedBookmarkScopeCurrent(document, paired_offer_id_, *target, expected,
                                    /*allow_completed=*/true)) {
      paired_offer_pending_ = false;
      if (IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents))
        ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for confirmation.");
      return;
    }
    // A durable model write is not authority to publish the local completion:
    // recheck every original stamped receipt before changing preferences.
    auto work = base::BindOnce(
        [](base::FilePath path, std::string journal,
           std::vector<edge::EdgeSyncPipeAccess> captured,
           base::ListValue selection, base::DictValue primary,
           scoped_refptr<PairedJoinAttempt> attempt) {
          auto verified = ReconcilePairedJoinJournal(
              path, captured, selection, primary, true, attempt,
              /*allow_replay=*/false);
          return verified && verified->first == journal && !attempt->retired();
        }, owner->GetPath(), multi_pipe_journal_, multi_pipe_receipt_accesses_,
        pending_join_selection_.Clone(), paired_offer_->Clone(), multi_pipe_retirement_);
    auto [done, refused] = base::SplitOnceCallback(base::BindOnce(
        &WelcomeMessageHandler::PublishJoinCompletionPref,
        weak_factory_.GetWeakPtr(), document, std::move(callback_id),
        std::move(target), std::move(expected)));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives(),
                        base::TaskPriority::USER_VISIBLE},
            std::move(work), std::move(done)))
      std::move(refused).Run(false);
  }

  void PublishJoinCompletionPref(content::WeakDocumentPtr document,
                                 base::Value callback_id,
                                 base::WeakPtr<Profile> target,
                                 base::DictValue expected, bool confirmed) {
    auto* contents = web_ui()->GetWebContents();
    auto* owner = contents ? Profile::FromBrowserContext(contents->GetBrowserContext()) : nullptr;
    const auto live = edge::GetLiveSyncPipeAccesses();
    const bool all_leases_current = owner && !multi_pipe_receipt_accesses_.empty() &&
        std::ranges::all_of(multi_pipe_receipt_accesses_, [&](const auto& captured) {
          return captured.owner_profile_path == owner->GetPath() &&
              std::ranges::any_of(live, [&](const auto& current) {
                return current.owner_profile_path == owner->GetPath() &&
                       SamePairedAccess(captured, current);
              });
        });
    if (!confirmed || !target || !owner || !paired_offer_ || !all_leases_current ||
        !PairedBookmarkScopeCurrent(document, paired_offer_id_, *target, expected,
                                    /*allow_completed=*/true)) {
      paired_offer_pending_ = false;
      if (IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents))
        ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for confirmation.");
      return;
    }
    const auto* sync_id = expected.FindString("sync_profile");
    const auto attempt = sync_id ? BookmarkAttemptForTarget(expected, *sync_id)
                                 : std::nullopt;
    auto* service = LocalOrSyncableBookmarkSyncServiceFactory::GetForProfile(target.get());
    if (!attempt || !service || !service->HasCompletedJoinAttempt(*attempt)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown",
                 "The bookmark confirmation could not be recorded.");
      return;
    }
    target->GetPrefs()->SetDict(sync::kCompletedPairedBookmarkJoinPref,
        base::DictValue().Set("pending", expected.Clone()).Set("attempt", *attempt));
    target->GetPrefs()->SetBoolean(sync::kSyncBookmarksPref, true);
    target->GetPrefs()->ClearPref(sync::kPairedBookmarkJoinPref);
    target->GetPrefs()->CommitPendingWrite(base::BindOnce(
        &WelcomeMessageHandler::FinishJoinCompletionPref,
        weak_factory_.GetWeakPtr(), document, std::move(callback_id),
        std::move(target), std::move(expected)));
  }

  void FinishJoinCompletionPref(content::WeakDocumentPtr document,
                                base::Value callback_id,
                                base::WeakPtr<Profile> target,
                                base::DictValue expected) {
    auto* contents = web_ui()->GetWebContents();
    auto* owner = contents ? Profile::FromBrowserContext(contents->GetBrowserContext()) : nullptr;
    if (!target || !owner || !paired_offer_ ||
        !PairedBookmarkScopeCurrent(document, paired_offer_id_, *target, expected,
                                    /*allow_completed=*/true)) {
      paired_offer_pending_ = false;
      if (IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents))
        ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for confirmation.");
      return;
    }
    if (!multi_pipe_settlements_.empty() &&
        ++multi_pipe_settlement_index_ < multi_pipe_settlements_.size()) {
      CancelPairedBookmarkAttempt();
      StartNextPlanSettlement(document, std::move(callback_id));
      return;
    }
    if (!FinalPlanSnapshotCurrent(document)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for final confirmation. Try again.");
      return;
    }
    std::vector<PairedJoinPrefExpectation> completed;
    std::vector<std::string> attempts;
    for (const auto& [path, value] : multi_pipe_settlements_) {
      const auto id = BookmarkAttemptForTarget(value.pending, value.sync_id);
      if (!id) {
        paired_offer_pending_ = false;
        ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for confirmation.");
        return;
      }
      completed.push_back({path, value.sync_id, value.pending.Clone()});
      attempts.push_back(*id);
    }
    std::vector<std::pair<base::FilePath, PairedBookmarkTarget>> final_targets;
    for (const auto& [path, value] : multi_pipe_final_targets_) {
      final_targets.emplace_back(path, PairedBookmarkTarget{
          value.sync_id, value.mapping_key, value.directory, value.personal,
          value.pending.Clone()});
    }
    auto work = base::BindOnce(
        [](base::FilePath path, base::FilePath user_data, std::string journal,
           std::vector<edge::EdgeSyncPipeAccess> captured, base::ListValue selection,
           base::DictValue primary, scoped_refptr<PairedJoinAttempt> attempt,
           std::vector<PairedJoinPrefExpectation> completed,
           std::vector<std::string> attempts,
           std::vector<std::pair<base::FilePath, PairedBookmarkTarget>> targets) {
          if (completed.empty() || completed.size() != attempts.size())
            return false;
          for (size_t i = 0; i < completed.size(); ++i) {
            if (!VerifyCompletedPairedJoinPrefs(completed[i].profile,
                    completed[i].sync_id, completed[i].pending, attempts[i]))
              return false;
          }
          auto verified = ReconcilePairedJoinJournal(path, captured, selection, primary,
              true, attempt, /*allow_replay=*/false);
          if (!verified || verified->first != journal || attempt->retired())
            return false;
          for (const auto& [target_path, target] : targets) {
            if (!VerifyPairedJoinMapping(user_data, target.mapping_key, target.directory) ||
                !VerifyPairedJoinPrefs(target_path, target.sync_id, target.pending))
              return false;
          }
          for (size_t i = 0; i < completed.size(); ++i) {
            if (!VerifyCompletedPairedJoinPrefs(completed[i].profile,
                    completed[i].sync_id, completed[i].pending, attempts[i]))
              return false;
          }
          return !attempt->retired() && CompletePairedJoinJournal(
              path, journal,
              base::BindRepeating(&PairedJoinAttempt::CommitIfCurrent, attempt));
        }, owner->GetPath(), g_browser_process->profile_manager()->user_data_dir(),
        multi_pipe_journal_, multi_pipe_receipt_accesses_,
        pending_join_selection_.Clone(), paired_offer_->Clone(), multi_pipe_retirement_,
        std::move(completed), std::move(attempts), std::move(final_targets));
    auto [done, refused] = base::SplitOnceCallback(base::BindOnce(
        &WelcomeMessageHandler::FinishDurableJoinSettlement,
        weak_factory_.GetWeakPtr(), document, std::move(callback_id)));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives(),
                        base::TaskPriority::USER_VISIBLE},
            std::move(work), std::move(done)))
      std::move(refused).Run(false);
  }

  void FinishDurableJoinSettlement(content::WeakDocumentPtr document,
                                   base::Value callback_id, bool cleared) {
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents))
      return;
    if (!cleared || !FinalPlanSnapshotCurrent(document)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for confirmation.");
      return;
    }
    auto* owner = Profile::FromBrowserContext(contents->GetBrowserContext());
    multi_pipe_journal_.clear();
    owner->GetPrefs()->ClearPref(sync::kResumePairedJoinPlanPref);
    owner->GetPrefs()->CommitPendingWrite();
    FinishPairedBookmarks(document, std::move(callback_id), sync::BookmarkJoinOutcome::kApplied);
  }

  bool FinalPlanSnapshotCurrent(content::WeakDocumentPtr document) {
    auto* contents = web_ui()->GetWebContents();
    auto* owner = contents ? Profile::FromBrowserContext(contents->GetBrowserContext()) : nullptr;
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
    if (!owner || !manager || !local || multi_pipe_final_targets_.empty() ||
        multi_pipe_receipt_accesses_.empty() ||
        !IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents) ||
        !IsCurrentPairedOffer(*owner, paired_offer_id_) ||
        !multi_pipe_retirement_ || multi_pipe_retirement_->retired())
      return false;
    const auto live = edge::GetLiveSyncPipeAccesses();
    for (const auto& captured : multi_pipe_receipt_accesses_) {
      if (captured.owner_profile_path != owner->GetPath() ||
          std::ranges::none_of(live, [&](const auto& route) {
            return route.owner_profile_path == owner->GetPath() &&
                   SamePairedAccess(captured, route);
          }))
        return false;
    }
    const auto& mappings = local->GetDict(prefs::kMagicanWorkspaceProfiles);
    for (const auto& [path, value] : multi_pipe_final_targets_) {
      auto* target = manager->GetProfileByPath(path);
      const auto* directory = mappings.FindString(value.mapping_key);
      const auto* binding = value.pending.FindDict("binding");
      const auto* set = binding ? binding->FindString("sign_in_set") : nullptr;
      const auto mode = set ? pending_join_modes_.FindBool(*set) : std::nullopt;
      if (!target || !directory || *directory != value.directory || !mode ||
          !PairedBookmarkScopeCurrent(document, paired_offer_id_, *target,
                                      value.pending, /*allow_completed=*/true))
        return false;
      if (*mode) {
        const auto id = BookmarkAttemptForTarget(value.pending, value.sync_id);
        auto* service = LocalOrSyncableBookmarkSyncServiceFactory::GetForProfile(target);
        const auto& completed = target->GetPrefs()->GetDict(sync::kCompletedPairedBookmarkJoinPref);
        const auto* recorded = completed.FindString("attempt");
        const auto* recorded_pending = completed.FindDict("pending");
        if (!id || !service || !service->HasCompletedJoinAttempt(*id) ||
            !recorded || *recorded != *id || !recorded_pending ||
            *recorded_pending != value.pending ||
            !target->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).empty() ||
            !target->GetPrefs()->GetBoolean(sync::kSyncBookmarksPref))
          return false;
      }
    }
    return true;
  }

  void CancelPairedBookmarkAttempt() {
    paired_bookmark_deadline_.Stop();
    paired_bookmark_weak_factory_.InvalidateWeakPtrs();
    if (auto* target = staged_bookmark_profile_.get()) {
      sync::AllowStagedBookmarkSync(*target, false);
    }
    staged_bookmark_profile_.reset();
  }

  bool PairedBookmarkScopeCurrent(content::WeakDocumentPtr document,
                                  std::string_view offer_id,
                                  Profile& target,
                                  const base::DictValue& expected,
                                  bool allow_completed = false) {
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents)) {
      return false;
    }
    auto* owner = Profile::FromBrowserContext(contents->GetBrowserContext());
    if (!IsCurrentPairedOffer(*owner, offer_id)) {
      return false;
    }
    if (!multi_pipe_journal_.empty()) {
      const auto* workspace = expected.FindString("workspace");
      const auto* sync_id = expected.FindString("sync_profile");
      const auto plan = base::JSONReader::ReadDict(multi_pipe_journal_,
                                                   base::JSON_PARSE_RFC);
      const auto* rows = plan ? plan->FindList("attempts") : nullptr;
      if (!workspace || !sync_id || !rows ||
          !BookmarkAttemptForTarget(expected, *sync_id))
        return false;
      const auto routes = edge::GetLiveSyncPipeAccesses();
      for (const auto& row : *rows) {
        const auto* value = row.GetIfDict();
        const auto* row_workspace = value ? value->FindString("workspace") : nullptr;
        const auto* offer = value ? value->FindDict("offer") : nullptr;
        if (!row_workspace || *row_workspace != *workspace || !offer)
          continue;
        for (const auto& captured : multi_pipe_receipt_accesses_) {
          if (captured.workspace != *workspace ||
              captured.owner_profile_path != owner->GetPath() ||
              std::ranges::none_of(routes, [&](const auto& current) {
                return current.owner_profile_path == owner->GetPath() &&
                       SamePairedAccess(captured, current);
              }))
            continue;
          const auto fresh = ResolvePairedBookmarkTarget(*owner, *offer, captured);
          const auto active = sync::ActiveSyncSettings(target);
          const auto& pending = target.GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref);
          const auto& completed = target.GetPrefs()->GetDict(sync::kCompletedPairedBookmarkJoinPref);
          const auto* completed_pending = completed.FindDict("pending");
          const auto* completed_attempt = completed.FindString("attempt");
          const auto attempt = BookmarkAttemptForTarget(expected, *sync_id);
          const bool pending_current = pending == expected ||
              (allow_completed && pending.empty() && completed_pending &&
               *completed_pending == expected && completed_attempt && attempt &&
               *completed_attempt == *attempt);
          return fresh && fresh->directory == target.GetPath().BaseName().AsUTF8Unsafe() &&
                 fresh->pending == expected && active && active->pipe_scope &&
                 active->route == sync::SyncRoute::kPipe &&
                 active->sync_profile_id == *sync_id &&
                 active->pipe_scope->owner == owner->GetPath().AsUTF8Unsafe() &&
                 active->pipe_scope->principal == captured.principal &&
                 active->pipe_scope->origin == captured.engine_origin.spec() &&
                 active->pipe_scope->workspace == captured.workspace &&
                 active->pipe_scope->device == captured.device_id &&
                 active->pipe_scope->server == captured.lease->server_id() &&
                 active->pipe_scope->peer == captured.lease->peer_node_id() &&
                 pending_current;
        }
      }
      return false;
    }
    const auto routes = edge::GetLiveSyncPipeAccesses();
    const bool route = std::ranges::any_of(routes, [&](const auto& current) {
      return current.owner_profile_path == owner->GetPath() &&
             SamePairedAccess(current, *paired_offer_access_);
    });
    const auto fresh = ResolvePairedBookmarkTarget(*owner, *paired_offer_,
                                                   *paired_offer_access_);
    return route && fresh &&
           fresh->directory == target.GetPath().BaseName().AsUTF8Unsafe() &&
           fresh->pending == expected &&
           target.GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref) ==
               expected;
  }

  void HandlePairedBookmarkAction(const base::Value& callback_id,
                                  const base::DictValue& args,
                                  Profile& owner,
                                  content::RenderFrameHost& frame,
                                  content::WebContents& contents,
                                  bool consume_activation) {
    const auto& offer_id = *args.FindString("offerId");
    if (paired_offer_pending_ || !verified_paired_key_ ||
        !IsPairedSyncDocument(&frame, &contents) ||
        !IsCurrentPairedOffer(owner, offer_id)) {
      ReplyError(callback_id, "sync_unavailable",
                 "Check the sync offer and code again.");
      return;
    }
    if (consume_activation && !frame.ConsumeTransientUserActivation()) {
      ReplyError(callback_id, "interaction_required", "Choose in Welcome.");
      return;
    }
    const auto scoped = ResolvePairedBookmarkTarget(owner, *paired_offer_,
                                                    *paired_offer_access_);
    if (!scoped) {
      ReplyError(
          callback_id, "wrong_sign_in_set",
          "Open this workspace on this Mac, then check the sync offer again.");
      return;
    }

    const auto* choice = args.FindString("choice");
    paired_offer_pending_ = true;
    auto admit = base::BindOnce(&VerifyPairedSyncCode, *paired_offer_access_,
                                paired_offer_->Clone(), *verified_paired_key_);
    auto reply =
        base::BindOnce(&WelcomeMessageHandler::LoadPairedBookmarkTarget,
                       weak_factory_.GetWeakPtr(), frame.GetWeakDocumentPtr(),
                       callback_id.Clone(), offer_id, scoped->directory,
                       choice ? std::optional(*choice) : std::nullopt);
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            std::move(admit), std::move(reply))) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_unavailable",
                 "Check the sync offer again.");
    }
  }

  void LoadPairedBookmarkTarget(content::WeakDocumentPtr document,
                                base::Value callback_id,
                                std::string offer_id,
                                std::string directory,
                                std::optional<std::string> choice,
                                VerifiedPairedSyncCode verification) {
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents)) {
      paired_offer_pending_ = false;
      return;
    }
    auto* owner = Profile::FromBrowserContext(contents->GetBrowserContext());
    auto* manager =
        g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager ||
        verification.state != VerifiedPairedSyncCode::State::kVerified ||
        !IsCurrentPairedOffer(*owner, offer_id)) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_unavailable",
                 "Check the sync offer again.");
      return;
    }
    manager->LoadProfileByPath(
        manager->user_data_dir().Append(
            base::FilePath::FromUTF8Unsafe(directory)),
        /*incognito=*/false,
        base::BindOnce(&WelcomeMessageHandler::FinishPairedBookmarkTarget,
                       weak_factory_.GetWeakPtr(), document,
                       std::move(callback_id), std::move(offer_id),
                       std::move(choice)));
  }

  void FinishPairedBookmarkTarget(content::WeakDocumentPtr document,
                                  base::Value callback_id,
                                  std::string offer_id,
                                  std::optional<std::string> choice,
                                  Profile* target) {
    auto* contents = web_ui()->GetWebContents();
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(), contents)) {
      paired_offer_pending_ = false;
      return;
    }
    auto* owner = Profile::FromBrowserContext(contents->GetBrowserContext());
    const auto route = edge::GetSyncPipeAccess();
    const auto scoped = IsCurrentPairedOffer(*owner, offer_id) && route &&
                                SamePairedAccess(*route, *paired_offer_access_)
                            ? ResolvePairedBookmarkTarget(
                                  *owner, *paired_offer_, *paired_offer_access_)
                            : std::nullopt;
    if (!target || !scoped || !IsRegularProfile(target) ||
        target->GetPath().BaseName().AsUTF8Unsafe() != scoped->directory ||
        !verified_paired_key_) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "wrong_sign_in_set",
                 "The local sign-in set changed.");
      return;
    }

    auto& prefs = *target->GetPrefs();
    const auto desired = sync::ReadSyncSettings(prefs);
    const auto& pending = prefs.GetDict(sync::kPairedBookmarkJoinPref);
    auto same_pipe = [&](const std::optional<sync::SyncSettings>& settings) {
      return settings && settings->route == sync::SyncRoute::kPipe &&
             settings->sync_profile_id == scoped->sync_id;
    };
    const auto active = sync::ActiveSyncSettings(*target);
    if (prefs.IsManagedPreference(syncer::prefs::kEnableLocalSyncBackend) ||
        (!pending.empty() && pending != scoped->pending) ||
        (pending.empty() &&
         (desired || active ||
          prefs.GetBoolean(syncer::prefs::kEnableLocalSyncBackend))) ||
        (desired && !same_pipe(desired)) || (active && !same_pipe(active))) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_already_configured",
                 "This sign-in set already has a sync configuration. Review it "
                 "in Settings.");
      return;
    }
    if (!choice) {
      paired_offer_pending_ = false;
      if (pending.empty() || !same_pipe(desired) || active) {
        ReplyError(callback_id, "sync_unavailable",
                   "Sync does not need a restart.");
        return;
      }
      owner->GetPrefs()->SetBoolean(sync::kResumePairedBookmarkJoinPref, true);
      ResolveJavascriptCallback(
          callback_id, base::DictValue().Set("ok", true).Set("value", true));
      chrome::AttemptRestart();
      return;
    }

    if (pending.empty()) {
      auto* local_state = g_browser_process->local_state();
      if (scoped->personal &&
          !local_state->GetDict(prefs::kMagicanWorkspaceProfiles)
               .contains(scoped->mapping_key)) {
        ScopedDictPrefUpdate mappings(local_state,
                                      prefs::kMagicanWorkspaceProfiles);
        mappings->Set(scoped->mapping_key, scoped->directory);
      }
      prefs.SetDict(sync::kPairedBookmarkJoinPref, scoped->pending.Clone());
    }
    if (!same_pipe(active)) {
      if (!same_pipe(desired)) {
        prefs.ClearPref(syncer::prefs::kMagicanSyncExtensions);
        prefs.ClearPref(syncer::prefs::kMagicanExtensionCatalogInventory);
      }
      prefs.SetString(sync::kSyncProfileIdPref, scoped->sync_id);
      prefs.SetString(sync::kSyncRoutePref, sync::kRoutePipe);
      prefs.SetBoolean(syncer::prefs::kEnableLocalSyncBackend, true);
      // Resume after a normal relaunch even if the owner defers Restart.
      owner->GetPrefs()->SetBoolean(sync::kResumePairedBookmarkJoinPref, true);
      paired_offer_pending_ = false;
      ResolveJavascriptCallback(
          callback_id,
          base::DictValue().Set("ok", true).Set("value", "restart_required"));
      return;
    }

    sync::InstallVerifiedPairedSyncKey(
        *target, scoped->sync_id, *verified_paired_key_,
        base::BindOnce(&WelcomeMessageHandler::StagePairedBookmarks,
                       weak_factory_.GetWeakPtr(), document,
                       std::move(callback_id), std::move(offer_id),
                       target->GetWeakPtr(), scoped->pending.Clone(),
                       scoped->sync_id,
                       *choice == "replace" ? sync::BookmarkJoinChoice::kReplace
                                            : sync::BookmarkJoinChoice::kKeep));
  }

  void StagePairedBookmarks(content::WeakDocumentPtr document,
                            base::Value callback_id,
                            std::string offer_id,
                            base::WeakPtr<Profile> target,
                            base::DictValue expected,
                            std::string sync_id,
                            sync::BookmarkJoinChoice choice,
                            bool key_installed) {
    if (!key_installed || !target ||
        !PairedBookmarkScopeCurrent(document, offer_id, *target, expected)) {
      paired_offer_pending_ = false;
      if (IsPairedSyncDocument(document.AsRenderFrameHostIfValid(),
                               web_ui()->GetWebContents())) {
        ReplyError(callback_id, "sync_unavailable",
                   "The sync key could not be installed.");
      }
      return;
    }

    auto guard = base::BindRepeating(
        [](base::WeakPtr<WelcomeMessageHandler> handler,
           content::WeakDocumentPtr document, std::string_view id,
           base::WeakPtr<Profile> target, const base::DictValue& expected) {
          return handler && target &&
                 handler->PairedBookmarkScopeCurrent(document, id, *target,
                                                     expected);
        },
        paired_bookmark_weak_factory_.GetWeakPtr(), document, offer_id, target,
        expected.Clone());
    paired_bookmark_deadline_.Start(
        FROM_HERE, base::Minutes(2),
        base::BindOnce(&WelcomeMessageHandler::FinishPairedBookmarks,
                       weak_factory_.GetWeakPtr(), document,
                       callback_id.Clone(),
                       sync::BookmarkJoinOutcome::kUnavailable));

    sync::StageBookmarkJoin(
        *target, std::move(sync_id), choice, std::move(guard),
        base::BindOnce(
            [](base::WeakPtr<WelcomeMessageHandler> handler,
               base::WeakPtr<Profile> target) {
              if (handler && target) {
                handler->staged_bookmark_profile_ = target;
                sync::AllowStagedBookmarkSync(*target, true);
              }
            },
            paired_bookmark_weak_factory_.GetWeakPtr(), target),
        base::BindOnce(
            [](base::WeakPtr<WelcomeMessageHandler> handler,
               content::WeakDocumentPtr document, base::Value callback_id,
               base::WeakPtr<Profile> target, base::DictValue expected,
               sync::BookmarkJoinOutcome outcome) {
              if (handler) {
                handler->paired_bookmark_deadline_.Stop();
              }
              // The processor callback may be on its initial-merge stack.
              base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
                  FROM_HERE,
                  base::BindOnce(
                      [](base::WeakPtr<WelcomeMessageHandler> handler,
                         content::WeakDocumentPtr document,
                         base::Value callback_id, base::WeakPtr<Profile> target,
                         base::DictValue expected,
                         sync::BookmarkJoinOutcome outcome) {
                        if (outcome == sync::BookmarkJoinOutcome::kApplied &&
                            target &&
                            target->GetPrefs()->GetDict(
                                sync::kPairedBookmarkJoinPref) == expected) {
                          target->GetPrefs()->SetBoolean(
                              sync::kSyncBookmarksPref, true);
                          target->GetPrefs()->ClearPref(
                              sync::kPairedBookmarkJoinPref);
                        }
                        if (handler) {
                          handler->FinishPairedBookmarks(
                              document, std::move(callback_id), outcome);
                        }
                      },
                      handler, document, std::move(callback_id), target,
                      std::move(expected), outcome));
            },
            paired_bookmark_weak_factory_.GetWeakPtr(), document,
            std::move(callback_id), target, std::move(expected)));
  }

  void FinishPairedBookmarks(content::WeakDocumentPtr document,
                             base::Value callback_id,
                             sync::BookmarkJoinOutcome outcome) {
    CancelPairedBookmarkAttempt();
    paired_offer_pending_ = false;
    if (!IsPairedSyncDocument(document.AsRenderFrameHostIfValid(),
                              web_ui()->GetWebContents())) {
      return;
    }
    auto* owner = Profile::FromBrowserContext(web_ui()->GetWebContents()->GetBrowserContext());
    if (!owner || !multi_pipe_retirement_ || multi_pipe_retirement_->retired() ||
        !IsCurrentPairedOffer(*owner, paired_offer_id_)) {
      ReplyError(callback_id, "sync_outcome_unknown", "The join is waiting for its pairing. Try again.");
      return;
    }
    switch (outcome) {
      case sync::BookmarkJoinOutcome::kWrongSet:
        ReplyError(callback_id, "wrong_sign_in_set",
                   "The sign-in set or pairing changed.");
        return;
      case sync::BookmarkJoinOutcome::kBackupFailed:
        ReplyError(callback_id, "bookmark_backup_failed",
                   "Could not back up this Mac’s bookmarks. Try again before "
                   "replacing them.");
        return;
      case sync::BookmarkJoinOutcome::kUnreadable:
        ReplyError(callback_id, "bookmarks_unreadable",
                   "The synced bookmarks are missing or cannot be read.");
        return;
      case sync::BookmarkJoinOutcome::kTooLarge:
        ReplyError(callback_id, "bookmark_sync_too_large",
                   "There are too many bookmarks to sync.");
        return;
      case sync::BookmarkJoinOutcome::kUnavailable:
        ReplyError(
            callback_id, "bookmark_sync_unavailable",
            "Bookmark sync has not finished. Check the pairing and try again.");
        return;
      case sync::BookmarkJoinOutcome::kApplied:
        break;
    }
    DiscardVerifiedJoinKey();
    pending_bookmark_choices_.clear();
    ResolveJavascriptCallback(
        callback_id, base::DictValue().Set("ok", true).Set("value", "applied"));
  }

  void HandlePairedSyncOffer(const base::Value& callback_id,
                             const std::string* offer_id,
                             Profile& profile,
                             content::RenderFrameHost& frame,
                             content::WebContents& contents) {
    const edge::SelectedInstallationVersion selection_revision = edge::SelectedInstallationRevision(profile);
    if (frame.GetLastCommittedURL() != GURL(kWelcomeUrl) ||
        contents.GetController().GetPendingEntry()) {
      ReplyError(callback_id, "wrong_surface",
                 "Open Welcome to join this Mac.");
      return;
    }
    if (paired_offer_pending_) {
      ReplyError(callback_id, "sync_busy", "Wait for the current sync check.");
      return;
    }
    auto* service = edge::GetEdgeSettingsService(profile);
    auto access = service ? service->GetSyncPipeAccess() : std::nullopt;
    if (!selection_revision.session || selection_revision != edge::SelectedInstallationRevision(profile) || !access ||
        (offer_id && (*offer_id != paired_offer_id_ || !paired_offer_ ||
                      !paired_offer_access_ ||
                      !IsCurrentPairedOffer(profile, *offer_id) ||
                      !SamePairedAccess(*access, *paired_offer_access_)))) {
      ReplyError(callback_id, "sync_unavailable",
                 "Check the current pairing and try again.");
      return;
    }
    if (offer_id && !frame.ConsumeTransientUserActivation()) {
      ReplyError(callback_id, "interaction_required",
                 "Select Confirm in Welcome.");
      return;
    }
    paired_offer_pending_ = true;
    auto confirmed_offer =
        offer_id ? std::optional(paired_offer_->Clone()) : std::nullopt;
    scoped_refptr<PairedJoinAttempt> confirmation_attempt;
    if (offer_id) {
      confirmation_attempt = NewGuardedJoinAttempt(frame.GetWeakDocumentPtr());
      multi_pipe_retirement_ = confirmation_attempt;
    } else {
      paired_offer_.reset();
      paired_offer_access_.reset();
      paired_offer_revision_.reset();
      paired_offer_id_.clear();
    }
    verified_paired_key_.reset();
    verified_join_keys_.clear();
    auto fetch = base::BindOnce(&FetchPairedSyncOfferGuarded, *access,
                                std::move(confirmed_offer),
                                std::move(confirmation_attempt));
    auto reply =
        base::BindOnce(&WelcomeMessageHandler::FinishPairedSyncOffer,
                       weak_factory_.GetWeakPtr(), frame.GetWeakDocumentPtr(),
                       callback_id.Clone(), std::move(*access),
                       selection_revision);
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            std::move(fetch), std::move(reply))) {
      paired_offer_pending_ = false;
      ReplyError(callback_id, "sync_unavailable",
                 "The sync profile could not be checked.");
    }
  }

  void FinishPairedSyncOffer(content::WeakDocumentPtr document,
                             base::Value callback_id,
                             edge::EdgeSyncPipeAccess requested,
                             edge::SelectedInstallationVersion selection_revision,
                             std::optional<base::DictValue> offer) {
    paired_offer_pending_ = false;
    auto* frame = document.AsRenderFrameHostIfValid();
    auto* contents = web_ui()->GetWebContents();
    if (!IsJavascriptAllowed() || !contents || !frame ||
        frame != contents->GetPrimaryMainFrame() || !frame->IsActive() ||
        frame->GetLastCommittedURL() != GURL(kWelcomeUrl) ||
        contents->GetController().GetPendingEntry() ||
        !IsPackagedWelcomeWindow(*contents) ||
        !IsRegularProfile(contents->GetBrowserContext())) {
      return;
    }
    auto* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
    auto* service = edge::GetEdgeSettingsService(*profile);
    auto current = service ? service->GetSyncPipeAccess() : std::nullopt;
    if (selection_revision != edge::SelectedInstallationRevision(*profile) ||
        !current || !SamePairedAccess(requested, *current) || !offer) {
      ReplyError(callback_id, "sync_unavailable",
                 "The sync profile could not be checked.");
      return;
    }
    const auto* workspace = offer->FindString("workspace_label");
    const auto* sync_profile = offer->FindDict("profile");
    const auto* label =
        sync_profile ? sync_profile->FindString("label") : nullptr;
    if (!workspace || !label) {
      ResolveJavascriptCallback(
          callback_id,
          base::DictValue().Set("ok", true).Set("value", base::Value()));
      return;
    }
    paired_offer_id_ = base::Uuid::GenerateRandomV4().AsLowercaseString();
    auto display =
        base::DictValue()
            .Set("offerId", paired_offer_id_)
            .Set("workspaceLabel", *workspace)
            .Set("profileLabel", *label)
            .Set("confirmed",
                 sync_profile->FindBool("confirmed").value_or(false));
    paired_offer_ = std::move(offer);
    paired_offer_access_ = std::move(current);
    paired_offer_revision_ = selection_revision;
    ResolveJavascriptCallback(
        callback_id,
        base::DictValue().Set("ok", true).Set("value", std::move(display)));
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

  using WelcomeProfileProof = startup::StartupSession::WelcomeProfileProof;
  using WelcomeProofReply =
      base::OnceCallback<void(std::optional<WelcomeProfileProof>)>;

  bool FinishDocumentCurrent(content::WeakDocumentPtr document,
                             uintptr_t profile_key,
                             uint64_t route_revision) {
    auto* frame = document.AsRenderFrameHostIfValid();
    auto* contents = web_ui()->GetWebContents();
    return IsJavascriptAllowed() && frame && contents && frame->IsActive() &&
           frame == contents->GetPrimaryMainFrame() &&
           reinterpret_cast<uintptr_t>(Profile::FromBrowserContext(
               contents->GetBrowserContext())) == profile_key &&
           IsPackagedWelcomeWindow(*contents) &&
           settings::EngineRouteRevision() == route_revision &&
           (frame->GetLastCommittedURL() == GURL(kWelcomeUrl) ||
            frame->GetLastCommittedURL() == GURL(kWelcomeImportResumeUrl));
  }

  void StopFinishIdentityObserver() {
    finish_identity_deadline_.Stop();
    if (finish_identity_listener_) {
      startup::GetStartupSession().RemoveListener(finish_identity_listener_);
      finish_identity_listener_ = 0;
    }
  }

  void CancelFinishIdentityRead() {
    StopFinishIdentityObserver();
    pending_finish_identity_.Reset();
  }

  void OnFinishIdentity(uintptr_t profile_key, bool deadline) {
    if (!pending_finish_identity_) {
      return;
    }
    auto proof =
        startup::GetStartupSession().GetWelcomeProfileProof(profile_key);
    if (!proof && !deadline) {
      return;
    }
    StopFinishIdentityObserver();
    std::move(pending_finish_identity_).Run(std::move(proof));
  }

  void ReadFinishIdentity(const startup::CustodyOwner& owner,
                          uintptr_t profile_key,
                          content::WeakDocumentPtr document,
                          uint64_t route_revision,
                          WelcomeProofReply reply) {
    auto& startup_session = startup::GetStartupSession();
    startup_session.Touch(profile_key, owner.stable_id);
    if (auto proof = startup_session.GetWelcomeProfileProof(profile_key)) {
      std::move(reply).Run(std::move(proof));
      return;
    }
    pending_finish_identity_ = std::move(reply);
    finish_identity_listener_ = startup_session.AddListener(base::BindRepeating(
        [](base::WeakPtr<WelcomeMessageHandler> handler, uintptr_t profile_key,
           uintptr_t changed, bool) {
          if (handler && profile_key == changed) {
            handler->OnFinishIdentity(profile_key, /*deadline=*/false);
          }
        },
        weak_factory_.GetWeakPtr(), profile_key));
    finish_identity_deadline_.Start(
        FROM_HERE, base::Seconds(8),
        base::BindOnce(&WelcomeMessageHandler::OnFinishIdentity,
                       weak_factory_.GetWeakPtr(), profile_key,
                       /*deadline=*/true));
    const bool started = startup::StartPackagedAcquisition(
        owner, profile_key, finish_document_,
        base::BindRepeating(
            [](base::WeakPtr<WelcomeMessageHandler> handler,
               content::WeakDocumentPtr document, uintptr_t profile_key,
               uint64_t route_revision) {
              return handler && handler->FinishDocumentCurrent(
                                    document, profile_key, route_revision);
            },
            weak_factory_.GetWeakPtr(), document, profile_key, route_revision),
        /*explicit_retry=*/true);
    if (!started &&
        startup_session.acquisition_state(profile_key) !=
            startup::StartupSession::AcquisitionState::kConnecting) {
      OnFinishIdentity(profile_key, /*deadline=*/true);
    }
  }

  void DispatchProfileFinish(startup::CustodyOwner owner,
                             uintptr_t profile_key,
                             content::WeakDocumentPtr document,
                             base::Value callback_id,
                             FirstDropStep step,
                             base::DictValue args,
                             std::string path,
                             std::optional<std::string> body,
                             uint64_t route_revision,
                             std::optional<WelcomeProfileProof> proof) {
    if (!proof || proof->route_revision != route_revision ||
        !FinishDocumentCurrent(document, profile_key, route_revision)) {
      FinishFirstDrop(std::move(document), std::move(callback_id), step,
                      std::move(args), {}, route_revision, std::nullopt,
                      std::nullopt);
      return;
    }
    auto ticket = startup::ObserveCustody(owner);
    ticket.document = finish_document_;
    auto callbacks = base::SplitOnceCallback(base::BindOnce(
        &WelcomeMessageHandler::FinishFirstDrop, weak_factory_.GetWeakPtr(),
        document, std::move(callback_id), step, std::move(args), std::string(),
        route_revision, proof));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            base::BindOnce(
                [](startup::CustodyOwner owner, startup::CustodyTicket ticket,
                   WelcomeProfileProof proof, std::string path,
                   std::optional<std::string> body)
                    -> std::optional<first_drop::EngineReply> {
                  auto response = startup::FetchWelcomeProfile(
                      owner, ticket, proof, path, std::move(body));
                  if (!response) {
                    return std::nullopt;
                  }
                  return first_drop::EngineReply(
                      response->status,
                      base::JSONReader::ReadDict(response->body,
                                                 base::JSON_PARSE_RFC));
                },
                std::move(owner), std::move(ticket), *proof, std::move(path),
                std::move(body)),
            std::move(callbacks.first))) {
      std::move(callbacks.second).Run(std::nullopt);
    }
  }

  void HandleFirstDrop(const base::Value& callback_id,
                       std::string_view operation,
                       const base::DictValue& args,
                       content::RenderFrameHost& frame,
                       Profile& profile) {
    const bool submit = operation == first_drop::kSubmit;
    const bool finish = first_drop::IsFinishOperation(operation);
    // Starting or opening a Drop, and finishing Welcome, take a fresh click
    // in this document.
    if ((submit || finish || operation == first_drop::kOpen) &&
        !frame.ConsumeTransientUserActivation()) {
      ReplyError(callback_id, "interaction_required",
                 "Select that action in Welcome to continue.");
      return;
    }
    // Finish shares the Drop write guard. Reconcile can fence its request on
    // the engine, so it is a write too. The browser never retries either.
    bool& pending = submit || finish ? first_drop_write_pending_
                                     : first_drop_read_pending_;
    if (pending) {
      ReplyError(callback_id, "setup_busy",
                 "Wait for the current Drop request.");
      return;
    }
    const auto* submit_text = args.FindString("text");
    if (submit && submit_text && *submit_text == kFirstDropNotesQuizText) {
      const auto* offer_id = args.FindString("page_offer_id");
      if (!offer_id || args.Find("page_offer_ids")) {
        ReplyError(callback_id, "page_denied",
                   "Choose one selected tab for the notes quiz.");
        return;
      }
      const uint64_t route_revision = settings::EngineRouteRevision();
      pending = true;
      tab_offers_.ReadSelectedNote(
          profile, *offer_id,
          base::BindOnce(&WelcomeMessageHandler::FinishNoteQuizCapture,
                         weak_factory_.GetWeakPtr(), frame.GetWeakDocumentPtr(),
                         callback_id.Clone(), args.Clone(), route_revision));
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
    } else if (finish) {
      path = first_drop::FinishPath(operation, args);
      step = FirstDropStep::kFinishReconcile;
      if (operation == first_drop::kFinishComplete) {
        // The body is the validated request: scope, request_id, task_id?.
        auto json = base::WriteJson(args);
        if (!json) {
          ReplyError(callback_id, "invalid_request",
                     "Invalid Welcome request.");
          return;
        }
        step = FirstDropStep::kFinishComplete;
        body = std::move(*json);
      }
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
    if (finish) {
      auto owner = startup::MakeCustodyOwner(profile.GetPath());
      const auto profile_key = reinterpret_cast<uintptr_t>(&profile);
      const auto document = frame.GetWeakDocumentPtr();
      auto dispatch =
          base::BindOnce(&WelcomeMessageHandler::DispatchProfileFinish,
                         weak_factory_.GetWeakPtr(), owner, profile_key,
                         document, callback_id.Clone(), step, args.Clone(),
                         std::move(path), std::move(body), route_revision);
      ReadFinishIdentity(owner, profile_key, document, route_revision,
                         std::move(dispatch));
      return;
    }
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&FetchFirstDrop, std::move(path), std::move(body),
                       route_revision),
        base::BindOnce(&WelcomeMessageHandler::FinishFirstDrop,
                       weak_factory_.GetWeakPtr(), frame.GetWeakDocumentPtr(),
                       callback_id.Clone(), step, args.Clone(),
                       std::move(refusal), route_revision, std::nullopt));
  }

  void FinishNoteQuizCapture(
      content::WeakDocumentPtr welcome_document,
      base::Value callback_id,
      base::DictValue args,
      uint64_t route_revision,
      base::expected<WelcomeTabOffers::SelectedNote, std::string> selected) {
    auto* welcome_frame = welcome_document.AsRenderFrameHostIfValid();
    auto* welcome_contents = web_ui() ? web_ui()->GetWebContents() : nullptr;
    auto* profile = welcome_contents
                        ? Profile::FromBrowserContext(
                              welcome_contents->GetBrowserContext())
                        : nullptr;
    if (!welcome_frame || !welcome_contents || !profile ||
        welcome_contents->GetPrimaryMainFrame() != welcome_frame ||
        !IsJavascriptAllowed() || !IsPackagedWelcomeWindow(*welcome_contents) ||
        !IsRegularProfile(welcome_contents->GetBrowserContext())) {
      first_drop_write_pending_ = false;
      return;
    }
    std::string refusal;
    std::optional<std::string> body;
    FirstDropStep step = FirstDropStep::kSubmit;
    if (!selected) {
      refusal = selected.error();
      step = FirstDropStep::kRefusedSubmit;
    } else {
      auto note_input = first_drop::BuildNoteQuizInput(
          *profile, args, selected->document, std::move(selected->text));
      if (!note_input) {
        refusal = note_input.error();
        step = FirstDropStep::kRefusedSubmit;
      } else {
        body = base::WriteJson(first_drop::NoteQuizSubmitBody(
            args, std::move(note_input).value()));
        if (!body) {
          refusal = "unavailable";
          step = FirstDropStep::kRefusedSubmit;
        }
      }
    }
    const std::string path = step == FirstDropStep::kSubmit
                                 ? first_drop::SubmitPath(args)
                                 : first_drop::StatusPath(args);
    const FirstDropStep reply_step = step;
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&FetchFirstDrop, path, std::move(body), route_revision),
        base::BindOnce(&WelcomeMessageHandler::FinishFirstDrop,
                       weak_factory_.GetWeakPtr(), welcome_document,
                       std::move(callback_id), reply_step, std::move(args),
                       std::move(refusal), route_revision, std::nullopt));
  }

  void FinishFirstDrop(content::WeakDocumentPtr document,
                       base::Value callback_id,
                       FirstDropStep step,
                       base::DictValue args,
                       std::string refusal,
                       uint64_t route_revision,
                       std::optional<WelcomeProfileProof> proof,
                       std::optional<first_drop::EngineReply> reply) {
    (step == FirstDropStep::kSubmit || step == FirstDropStep::kRefusedSubmit ||
             step == FirstDropStep::kFinishComplete ||
             step == FirstDropStep::kFinishReconcile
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
    if ((step == FirstDropStep::kFinishComplete ||
         step == FirstDropStep::kFinishReconcile) &&
        (!proof || startup::GetStartupSession().GetWelcomeProfileProof(
                       reinterpret_cast<uintptr_t>(profile)) != proof)) {
      reply.reset();
    }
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
      case FirstDropStep::kFinishComplete:
        result = first_drop::FinishReply(reply, first_drop::kFinishComplete,
                                         args);
        break;
      case FirstDropStep::kFinishReconcile:
        result = first_drop::FinishReply(reply, first_drop::kFinishReconcile,
                                         args);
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
  bool join_workspaces_pending_ = false;
  std::vector<std::string> join_unpaired_workspaces_;
  std::optional<edge::EdgeSyncPipeAccess> join_roster_access_;
  std::optional<edge::SelectedInstallationVersion> join_roster_revision_;
  std::vector<edge::EdgeSyncPipeAccess> join_paired_accesses_;
  base::ListValue pending_join_selection_;
  bool pending_join_requires_code_ = false;
  std::string multi_pipe_journal_;
  bool multi_pipe_requires_restart_ = false;
  base::DictValue pending_join_modes_;
  base::DictValue requested_join_modes_;
  base::DictValue pending_bookmark_choices_;
  std::vector<std::pair<base::FilePath, PairedBookmarkTarget>> multi_pipe_staged_;
  std::vector<std::pair<base::FilePath, PairedBookmarkTarget>> multi_pipe_final_targets_;
  std::vector<std::pair<base::FilePath, PairedBookmarkTarget>> multi_pipe_settlements_;
  size_t multi_pipe_settlement_index_ = 0;
  std::vector<edge::EdgeSyncPipeAccess> multi_pipe_receipt_accesses_;
  scoped_refptr<PairedJoinAttempt> multi_pipe_retirement_ =
      base::MakeRefCounted<PairedJoinAttempt>();
  bool paired_offer_pending_ = false;
  std::optional<base::DictValue> paired_offer_;
  std::optional<edge::EdgeSyncPipeAccess> paired_offer_access_;
  std::optional<edge::SelectedInstallationVersion> paired_offer_revision_;
  std::string paired_offer_id_;
  std::optional<sync::SyncKey> verified_paired_key_;
  struct VerifiedJoinKey {
    base::DictValue offer;
    std::string stamp;
    sync::SyncKey key;
  };
  // Verified codes are kept per exact bound profile in the current pairing,
  // while Welcome works through the selected sign-in sets.
  std::map<std::string, VerifiedJoinKey> verified_join_keys_;
  base::WeakPtr<Profile> staged_bookmark_profile_;
  base::OneShotTimer paired_bookmark_deadline_;
  scoped_refptr<startup::CustodyLiveness> finish_document_ =
      base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);
  WelcomeProofReply pending_finish_identity_;
  uint64_t finish_identity_listener_ = 0;
  base::OneShotTimer finish_identity_deadline_;
  scoped_refptr<startup::CustodyLiveness> permission_document_ =
      base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);
  std::unique_ptr<WelcomeSpeech> speech_;
  bool join_approval_pending_ = false;
  std::string join_approval_request_;
  std::optional<edge::EdgeSyncPipeAccess> join_approval_access_;
  std::unique_ptr<theme::ProfileAppearanceObservation> appearance_observation_;
  // Invalidate both callback families before destroying the state they use.
  base::WeakPtrFactory<WelcomeMessageHandler> weak_factory_{this};
  base::WeakPtrFactory<WelcomeMessageHandler> paired_bookmark_weak_factory_{
      this};
};

WelcomeMessageHandler::WelcomeMessageHandler() = default;
WelcomeMessageHandler::~WelcomeMessageHandler() {
  CancelFinishIdentityRead();
  finish_document_->data.store(false);
  CancelPairedBookmarkAttempt();
  permission_document_->data.store(false);
  if (multi_pipe_retirement_) {
    multi_pipe_retirement_->Retire();
  }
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
