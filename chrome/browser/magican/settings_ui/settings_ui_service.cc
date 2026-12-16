// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/settings_ui_service.h"

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#include "base/base64.h"
#include "base/callback_list.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/environment.h"
#include "base/feature_list.h"
#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/functional/function_ref.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/ref_counted.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/scoped_observation.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/synchronization/waitable_event.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "base/unguessable_token.h"
#include "base/uuid.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/magican/apps_owner/android_authority_control.h"
#include "chrome/browser/magican/apps_owner/android_bootstrap_state.h"
#include "chrome/browser/magican/apps_owner/android_enrollment_control.h"
#include "chrome/browser/magican/apps_owner/android_owner_status.h"
#include "chrome/browser/magican/apps_owner/closed_object_json.h"
#include "chrome/browser/magican/apps_owner/macos_pairing_dispatch.h"
#include "chrome/browser/magican/browser_ui/vibedev_preview_frame.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/composer/composer_document.h"
#include "chrome/browser/magican/credential/credential_edge.h"
#include "chrome/browser/magican/credential/credential_engine_snapshot.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/drop_lite/drop_lite_document.h"
#include "chrome/browser/magican/edge/edge_browser.h"
#include "chrome/browser/magican/edge/edge_host.h"
#include "chrome/browser/magican/edge/edge_native_platform.h"
#include "chrome/browser/magican/edge/edge_protocol.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/helpers/supervisor.h"
#include "chrome/browser/magican/host/token_files.h"
#include "chrome/browser/magican/menus/host_gateway_client.h"
#include "chrome/browser/magican/runtime/container_create.h"
#include "chrome/browser/magican/runtime/container_runtime.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "chrome/browser/magican/runtime/port_check.h"
#include "chrome/browser/magican/runtime/runtime_facts.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/runtime/setup_plan.h"
#include "chrome/browser/magican/settings/settings_server.h"
#include "chrome/browser/magican/settings/settings_service.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/settings_ui/cua_driver_setup.h"
#include "chrome/browser/magican/settings_ui/paired_product_session.h"
#include "chrome/browser/magican/settings_ui/settings_local_state.h"
#include "chrome/browser/magican/settings_ui/shared_settings_page.h"
#include "chrome/browser/magican/settings_ui/sync_settings_handler.h"
#include "chrome/browser/magican/settings_ui/sync_settings_state.h"
#include "chrome/browser/magican/settings_ui/vibedev_project_tabs.h"
#include "chrome/browser/magican/shell/magican_quick_box.h"
#include "chrome/browser/magican/shell/magican_shell_controller.h"
#include "chrome/browser/magican/startup/doors_document.h"
#include "chrome/browser/magican/startup/startup_custody.h"
#include "chrome/browser/magican/startup/startup_packaged_exchange.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/magican/startup/vibedev_tab_history.h"
#include "chrome/browser/magican/startup/vibedev_terminal_focus.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "chrome/browser/magican/startup/workspace_shell_socket.h"
#include "chrome/browser/magican/sync/magican_sync_endpoint.h"
#include "chrome/browser/magican/sync/magican_sync_hub.h"
#include "chrome/browser/magican/sync/magican_sync_key_store.h"
#include "chrome/browser/magican/sync/magican_sync_passphrase.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"
#include "chrome/browser/magican/sync/magican_sync_service.h"
#include "chrome/browser/magican/welcome/paired_sync_join.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/sync/sync_service_factory.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/chrome_pages.h"
#include "chrome/browser/ui/dialogs/browser_dialogs.h"
#include "chrome/browser/ui/profiles/profile_picker.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/profiles/magican_workspace_switcher.h"
#include "chrome/common/chrome_paths.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_feed_first_url.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/common/pref_names.h"
#include "chrome/common/webui_url_constants.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/qr_code_generator/qr_code_generator.h"
#include "components/sync/base/passphrase_enums.h"
#include "components/sync/base/pref_names.h"
#include "components/sync/service/sync_service.h"
#include "components/sync/service/sync_user_settings.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/document_user_data.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/common/url_constants.h"
#include "crypto/secure_hash.h"
#include "crypto/sha2.h"
#include "extensions/buildflags/buildflags.h"
#include "net/base/url_util.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "ui/base/base_window.h"
#include "ui/base/models/dialog_model.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/base/page_transition_types.h"
#include "ui/shell_dialogs/select_file_dialog.h"
#include "ui/shell_dialogs/selected_file_info.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"
#include "url/origin.h"
#include "url/url_constants.h"
#if BUILDFLAG(ENABLE_EXTENSIONS)
#include "chrome/browser/extensions/sync/extension_sync_service.h"
#include "components/crx_file/id_util.h"
#include "extensions/browser/cws_item_service.pb.h"
#include "extensions/common/extension_urls.h"
#include "net/http/http_response_headers.h"
#include "net/http/http_status_code.h"
#endif

namespace magican::settings_ui {
namespace {

constexpr char kUnavailable[] = "Magican Settings is unavailable";
constexpr char kBadArguments[] = "Invalid Magican Settings arguments";
constexpr char kEngineUnavailable[] = "No valid Magican server is selected";
constexpr size_t kMaxPendingOperations = 8;

enum class Command {
  kSettingsGet,
  kSettingsSet,
  kCredentialStatus,
  kCredentialAuthorize,
  kSetupTokenSave,
  kSetupTokenClear,
  kCuaDriverInstall,
  kCuaDriverGrant,
  kCuaDriverCheck,
  kCredentialFetch,
  kEngineSignIn,
  kGetSelectedEngineState,
  kOpenSharedSettings,
  kOpenThisMacSettings,
  kOpenSkillsEnvironment,
  kGetEdgeClientStatus,
  kEnrollEdgeClient,
  kRevokeEdgeClient,
  kRetryEdgeClient,
  kSetEdgeBrowserControl,
  kOnboardingProgressGet,
  kOnboardingProgressPatch,
  kDesktopConversationGet,
  kDesktopConversationSelect,
  kAndroidAuthorityStatus,
  kAndroidBootstrapStatus,
  kAndroidBootstrapBegin,
  kAndroidBootstrapConfirm,
  kAndroidEnrollmentBegin,
  kAndroidEnrollmentCancel,
  kAndroidEnrollmentTargets,
  kAndroidProposalBegin,
  kAndroidProposalPending,
  kAndroidProposalConfirm,
  kAndroidRecoveryBegin,
  kAndroidRecoveryConfirm,
  kMacosPairingStatus,
  kMacosPairingBegin,
  kMacosPairingApprove,
  kMacosPairingRevoke,
  kMacosPairingReset,
  kSetTutorAudioFocus,
  kSetShortcutRecording,
  kGetHotkeyMapping,
  kRunVoiceRecordingTest,
  kOpenDrawOverlay,
};

std::optional<Command> ParseCommand(std::string_view command) {
  constexpr std::pair<std::string_view, Command> kCommands[] = {
      {"settingsGet", Command::kSettingsGet},
      {"settingsSet", Command::kSettingsSet},
      {"credentialStatus", Command::kCredentialStatus},
      {"credentialAuthorize", Command::kCredentialAuthorize},
      {"setupTokenSave", Command::kSetupTokenSave},
      {"setupTokenClear", Command::kSetupTokenClear},
      {"cuaDriverInstall", Command::kCuaDriverInstall},
      {"cuaDriverGrant", Command::kCuaDriverGrant},
      {"cuaDriverCheck", Command::kCuaDriverCheck},
      {"credentialFetch", Command::kCredentialFetch},
      {"engineSignIn", Command::kEngineSignIn},
      {"getSelectedEngineState", Command::kGetSelectedEngineState},
      {"openSharedSettings", Command::kOpenSharedSettings},
      {"openThisMacSettings", Command::kOpenThisMacSettings},
      {"openSkillsEnvironment", Command::kOpenSkillsEnvironment},
      {"getEdgeClientStatus", Command::kGetEdgeClientStatus},
      {"enrollEdgeClient", Command::kEnrollEdgeClient},
      {"revokeEdgeClient", Command::kRevokeEdgeClient},
      {"retryEdgeClient", Command::kRetryEdgeClient},
      {"setEdgeBrowserControl", Command::kSetEdgeBrowserControl},
      {"onboardingProgressGet", Command::kOnboardingProgressGet},
      {"onboardingProgressPatch", Command::kOnboardingProgressPatch},
      {"desktopConversationGet", Command::kDesktopConversationGet},
      {"desktopConversationSelect", Command::kDesktopConversationSelect},
      {"androidAuthorityStatus", Command::kAndroidAuthorityStatus},
      {"androidBootstrapStatus", Command::kAndroidBootstrapStatus},
      {"androidBootstrapBegin", Command::kAndroidBootstrapBegin},
      {"androidBootstrapConfirm", Command::kAndroidBootstrapConfirm},
      {"androidEnrollmentBegin", Command::kAndroidEnrollmentBegin},
      {"androidEnrollmentCancel", Command::kAndroidEnrollmentCancel},
      {"androidEnrollmentTargets", Command::kAndroidEnrollmentTargets},
      {"androidProposalBegin", Command::kAndroidProposalBegin},
      {"androidProposalPending", Command::kAndroidProposalPending},
      {"androidProposalConfirm", Command::kAndroidProposalConfirm},
      {"androidRecoveryBegin", Command::kAndroidRecoveryBegin},
      {"androidRecoveryConfirm", Command::kAndroidRecoveryConfirm},
      {"macosPairingStatus", Command::kMacosPairingStatus},
      {"macosPairingBegin", Command::kMacosPairingBegin},
      {"macosPairingApprove", Command::kMacosPairingApprove},
      {"macosPairingRevoke", Command::kMacosPairingRevoke},
      {"macosPairingReset", Command::kMacosPairingReset},
      {"setTutorAudioFocus", Command::kSetTutorAudioFocus},
      {"setShortcutRecording", Command::kSetShortcutRecording},
      {"getHotkeyMapping", Command::kGetHotkeyMapping},
      {"runVoiceRecordingTest", Command::kRunVoiceRecordingTest},
      {"openDrawOverlay", Command::kOpenDrawOverlay},
  };
  for (const auto& [name, value] : kCommands) {
    if (name == command) {
      return value;
    }
  }
  return std::nullopt;
}

std::optional<LocalStateCommand> LocalCommand(Command command) {
  switch (command) {
    case Command::kOnboardingProgressGet:
      return LocalStateCommand::kOnboardingGet;
    case Command::kOnboardingProgressPatch:
      return LocalStateCommand::kOnboardingPatch;
    case Command::kDesktopConversationGet:
      return LocalStateCommand::kConversationGet;
    case Command::kDesktopConversationSelect:
      return LocalStateCommand::kConversationSelect;
    default:
      return std::nullopt;
  }
}

bool IsMacosPairingCommand(Command command) {
  return command == Command::kMacosPairingStatus ||
         command == Command::kMacosPairingBegin ||
         command == Command::kMacosPairingApprove ||
         command == Command::kMacosPairingRevoke ||
         command == Command::kMacosPairingReset;
}

std::optional<apps_owner::AndroidEnrollmentControl> AndroidEnrollmentCommand(
    Command command) {
  using apps_owner::AndroidEnrollmentControl;
  switch (command) {
    case Command::kAndroidEnrollmentBegin:
      return AndroidEnrollmentControl::kBegin;
    case Command::kAndroidEnrollmentCancel:
      return AndroidEnrollmentControl::kCancel;
    case Command::kAndroidEnrollmentTargets:
      return AndroidEnrollmentControl::kListTargets;
    default:
      return std::nullopt;
  }
}

std::optional<apps_owner::AndroidAuthorityControl> AndroidAuthorityCommand(
    Command command) {
  using apps_owner::AndroidAuthorityControl;
  switch (command) {
    case Command::kAndroidProposalBegin:
      return AndroidAuthorityControl::kPropose;
    case Command::kAndroidProposalPending:
      return AndroidAuthorityControl::kPending;
    case Command::kAndroidProposalConfirm:
      return AndroidAuthorityControl::kConfirmProposal;
    case Command::kAndroidRecoveryBegin:
      return AndroidAuthorityControl::kBeginRecovery;
    case Command::kAndroidRecoveryConfirm:
      return AndroidAuthorityControl::kConfirmRecovery;
    default:
      return std::nullopt;
  }
}

bool IsSetupTokenChange(Command command) {
  return command == Command::kSetupTokenSave ||
         command == Command::kSetupTokenClear;
}

bool IsCuaDriverSetup(Command command) {
  return command == Command::kCuaDriverInstall ||
         command == Command::kCuaDriverGrant ||
         command == Command::kCuaDriverCheck;
}

bool AllowsCommand(SettingsSurface surface, Command command) {
  if (IsSetupTokenChange(command) || IsCuaDriverSetup(command) ||
      command == Command::kOpenSkillsEnvironment) {
    return surface == SettingsSurface::kThisMac;
  }
  if (command == Command::kAndroidAuthorityStatus ||
      command == Command::kAndroidBootstrapStatus ||
      command == Command::kAndroidBootstrapBegin ||
      command == Command::kAndroidBootstrapConfirm ||
      AndroidEnrollmentCommand(command) || AndroidAuthorityCommand(command) ||
      IsMacosPairingCommand(command)) {
    return surface == SettingsSurface::kThisMac;
  }
  if (surface == SettingsSurface::kDropLite) {
    return false;
  }
  if (surface == SettingsSurface::kLocalLogin) {
    return command == Command::kEngineSignIn;
  }
  if (command == Command::kEngineSignIn) {
    return surface == SettingsSurface::kServerSettings;
  }
  if (surface == SettingsSurface::kRunSetup) {
    return command == Command::kGetSelectedEngineState ||
           command == Command::kCredentialFetch;
  }
  if (surface == SettingsSurface::kSetup) {
    return command == Command::kOnboardingProgressGet ||
           command == Command::kOnboardingProgressPatch ||
           command == Command::kGetSelectedEngineState ||
           command == Command::kCredentialStatus ||
           command == Command::kCredentialFetch ||
           command == Command::kCredentialAuthorize;
  }
  if (surface == SettingsSurface::kHud) {
    return command == Command::kDesktopConversationGet ||
           command == Command::kDesktopConversationSelect ||
           command == Command::kGetSelectedEngineState ||
           command == Command::kSettingsGet ||
           command == Command::kCredentialFetch;
  }
  // Tutor focus is the narration mute on This Mac and Server Settings.
  // Shortcut capture, the mapping, and the recording test stay on This Mac.
  if (command == Command::kSetShortcutRecording ||
      command == Command::kGetHotkeyMapping ||
      command == Command::kRunVoiceRecordingTest) {
    return surface == SettingsSurface::kThisMac;
  }
  return true;
}

std::optional<GURL> UiOriginOverride() {
  GURL origin = chrome::GetMagicanUiOrigin();
  return chrome::IsValidMagicanUiOrigin(origin) ? std::make_optional(origin)
                                                : std::nullopt;
}

bool IsUiOriginOverride(const GURL& caller_origin) {
  const auto override = UiOriginOverride();
  return override &&
         url::Origin::Create(*override).IsSameOriginWith(caller_origin);
}

bool IsLoopback(const GURL& url) {
  return HasLoopbackHost(url);
}

base::DictValue DecodeServiceReply(std::string_view json) {
  auto reply = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  return reply ? std::move(*reply) : SettingsUiError(kUnavailable);
}

bool ValidArgs(Command command, const base::DictValue& args) {
  if (LocalCommand(command)) {
    return args.FindDict("key") != nullptr;
  }
  const size_t rebind_fields = args.FindString("rebindDisplayDigest") ? 1 : 0;
  if (command == Command::kAndroidBootstrapBegin) {
    return args.size() == 1 + rebind_fields && args.FindString("bootstrapNonce");
  }
  if (command == Command::kAndroidBootstrapConfirm) {
    return args.size() == 2 + rebind_fields && args.FindString("bootstrapNonce") &&
           args.FindString("desktopIdentityFingerprint");
  }
  if (const auto authority = AndroidAuthorityCommand(command)) {
    const auto bounded = [&](std::string_view name, size_t limit) {
      const auto* value = args.FindString(name);
      return value && !value->empty() && value->size() <= limit;
    };
    if (!bounded("origin", 4096)) {
      return false;
    }
    using apps_owner::AndroidAuthorityControl;
    switch (*authority) {
      case AndroidAuthorityControl::kPropose:
        return args.size() == 5 && bounded("targetRef", 192) &&
               bounded("reviewGeneration", 20) && bounded("operation", 32) &&
               args.FindList("allowedPackages");
      case AndroidAuthorityControl::kPending:
      case AndroidAuthorityControl::kBeginRecovery:
        return args.size() == 1;
      case AndroidAuthorityControl::kConfirmProposal:
        return args.size() == 4 && bounded("proposalId", 192) &&
               bounded("ownerGeneration", 20) && bounded("displayDigest", 71);
      case AndroidAuthorityControl::kConfirmRecovery:
        return args.size() == 5 && bounded("nonce", 192) &&
               bounded("displayDigest", 71) && bounded("localGeneration", 20) &&
               bounded("localReceiptDigest", 71);
    }
  }
  if (const auto enrollment = AndroidEnrollmentCommand(command)) {
    const auto* origin = args.FindString("origin");
    if (!origin || origin->size() > 4096) {
      return false;
    }
    using apps_owner::AndroidEnrollmentControl;
    switch (*enrollment) {
      case AndroidEnrollmentControl::kBegin:
        return args.size() == 3 && args.FindString("trustMode") &&
               args.FindString("connectionMode");
      case AndroidEnrollmentControl::kCancel:
        return args.size() == 2 && args.FindString("enrollmentId");
      case AndroidEnrollmentControl::kListTargets:
        return args.size() == 1;
    }
  }
  if (command == Command::kMacosPairingApprove) {
    return args.size() == 4 && args.FindString("setupId") &&
           args.FindString("expectedGeneration") &&
           args.FindString("expectedReviewMaterialDigest") &&
           args.FindString("cuaDriverBinary");
  }
  if (command == Command::kMacosPairingReset) {
    return args.size() == 4 && args.FindDict("challenge") &&
           args.FindString("expectedHostIdentityDigest") &&
           args.FindString("expectedGenerationFloor") &&
           args.FindString("expectedDesktopIdentityDigest");
  }
  if (command == Command::kSetEdgeBrowserControl) {
    return args.size() == 1 && args.FindBool("allowed").has_value();
  }
  if (command == Command::kSettingsSet) {
    const auto* document = args.FindString("document");
    return args.size() == 1 && document &&
           document->size() <= settings::kMaxSettingsDocumentBytes;
  }
  if (IsCuaDriverSetup(command)) {
    const auto* origin = args.FindString("origin");
    return args.size() == 1 && origin && !origin->empty() &&
           origin->size() <= 4096;
  }
  if (IsSetupTokenChange(command)) {
    const auto* origin = args.FindString("origin");
    const auto* token = args.FindString("token");
    if (!origin || origin->empty() || origin->size() > 4096) {
      return false;
    }
    if (command == Command::kSetupTokenClear) {
      return args.size() == 1;
    }
    return args.size() == 2 && token && !token->empty() &&
           token->size() <= 8192 &&
           std::ranges::all_of(*token, [](unsigned char value) {
             return value > 0x20 && value < 0x7f;
           });
  }
  if (command == Command::kCredentialAuthorize) {
    const auto* item = args.FindString("item");
    return args.size() == 1 && item &&
           (*item == "engine_session" || *item == "setup_admin");
  }
  if (command == Command::kEngineSignIn) {
    const auto* username = args.FindString("username");
    const auto* password = args.FindString("password");
    const auto* workspace = args.FindString("workspace");
    return args.size() == (workspace ? 3u : 2u) && username &&
           !username->empty() && username->size() <= 128 && password &&
           !password->empty() && password->size() <= 8192 &&
           (!workspace || workspace->size() <= 128);
  }
  if (command == Command::kCredentialFetch) {
    constexpr std::string_view kFields[] = {
        "method", "url",   "origin",       "headers",
        "body",   "admin", "read_session", "read_setup",
    };
    for (const auto [name, value] : args) {
      (void)value;
      if (!std::ranges::contains(kFields, name)) {
        return false;
      }
    }
    return args.FindString("url") && args.FindString("method");
  }
  if (command == Command::kSetTutorAudioFocus) {
    return args.size() == 1 && args.FindBool("active").has_value();
  }
  if (command == Command::kSetShortcutRecording) {
    return args.size() == 1 && args.FindBool("recording").has_value();
  }
  if (command == Command::kOpenSharedSettings ||
      command == Command::kOpenThisMacSettings) {
    const auto* section = args.FindString("section");
    return args.empty() ||
           (args.size() == 1 && section && section->size() <= 128 &&
            std::ranges::all_of(*section, [](char ch) {
              return base::IsAsciiAlphaNumeric(ch) || ch == '-' || ch == '_';
            }));
  }
  return args.empty();
}

constexpr char kRemoteUnavailable[] =
    "The browser Edge session is unavailable for the selected server";

std::optional<credential::EngineSessionTag> ReadBrowserEngineSession(
    const GURL& origin) {
  if (!edge::IsRemoteEdgeOrigin(origin) ||
      edge::ReadSelectedSettingsEngine() != origin ||
      !edge::BrowserEdgeSelected(host::ResolveGatewayRuntimeRoot())) {
    return std::nullopt;
  }
  return credential::ReadEngineSessionTag(origin);
}

void WipeOuterHeaders(credential::EdgeOuterHeaders& headers) {
  for (auto& header : headers) {
    std::ranges::fill(base::span(header.second), '\0');
  }
}

// This wrapper sits below the credential broker's existing method, URL,
// header and body checks. The underlying transport refuses redirects.
class RemoteSettingsTransport final : public credential::FetchTransport {
 public:
  explicit RemoteSettingsTransport(const GURL& origin)
      : origin_(origin), session_(ReadBrowserEngineSession(origin)) {}

  bool Ready() {
    if (!session_) {
      return false;
    }
    auto outer_headers = credential::ReadEdgeOuterHeaders(origin_);
    if (outer_headers) {
      WipeOuterHeaders(*outer_headers);
    }
    return outer_headers.has_value();
  }

  base::expected<credential::InboundHttp, std::string> Send(
      const credential::OutboundHttp& request) override {
    const GURL target(request.url);
    const bool health = request.method == "GET" && target.path() == "/health";
    const bool has_engine_bearer =
        std::ranges::any_of(request.headers, [](const auto& header) {
          return header.first == "authorization" &&
                 header.second.starts_with("Bearer ") &&
                 header.second.size() > 7;
        });
    if (!session_ || target.has_username() || target.has_password() ||
        !url::Origin::Create(origin_).IsSameOriginWith(target) ||
        (!health && !has_engine_bearer)) {
      return base::unexpected(std::string(kRemoteUnavailable));
    }
    auto outer_headers = credential::ReadEdgeOuterHeaders(origin_);
    if (!outer_headers) {
      return base::unexpected(std::string(kRemoteUnavailable));
    }
    if (ReadBrowserEngineSession(origin_) != session_) {
      WipeOuterHeaders(*outer_headers);
      return base::unexpected(std::string(kRemoteUnavailable));
    }
    for (const auto& outer : *outer_headers) {
      if (std::ranges::any_of(request.headers, [&outer](const auto& header) {
            return base::EqualsCaseInsensitiveASCII(outer.first, header.first);
          })) {
        WipeOuterHeaders(*outer_headers);
        return base::unexpected(std::string(kRemoteUnavailable));
      }
    }
    credential::OutboundHttp outbound = request;
    for (auto& header : *outer_headers) {
      outbound.headers.push_back(std::move(header));
    }
    auto response = transport_->Send(outbound);
    for (auto& header : outbound.headers) {
      std::ranges::fill(base::span(header.second), '\0');
    }
    std::ranges::fill(base::span(outbound.body), '\0');
    return response;
  }

 private:
  const GURL origin_;
  const std::optional<credential::EngineSessionTag> session_;
  std::unique_ptr<credential::FetchTransport> transport_ =
      credential::CreateUrlSessionTransport();
};

bool EngineConnected(const GURL& origin,
                     credential::FetchTransport& transport) {
  credential::OutboundHttp health;
  health.method = "GET";
  health.url = origin.Resolve("/health").spec();
  const auto response = transport.Send(health);
  return response && response->status >= 200 && response->status < 300;
}

std::unique_ptr<credential::FetchTransport> HealthTransport(
    const GURL& origin,
    const GURL& browser_edge_origin) {
  if (origin == browser_edge_origin) {
    auto outer = std::make_unique<RemoteSettingsTransport>(origin);
    if (outer->Ready()) {
      return outer;
    }
  }
  return credential::CreateUrlSessionTransport();
}

bool IsConnectedSettingsOrigin(const GURL& caller_origin,
                               const std::optional<GURL>& selected,
                               const GURL& browser_edge_origin) {
  const GURL effective_origin = chrome::IsPackagedMagicanUiUrl(caller_origin)
                                   ? GURL(chrome::kMagicianEngineOrigin)
                                   : caller_origin;
  return selected &&
         url::Origin::Create(*selected).IsSameOriginWith(effective_origin) &&
         EngineConnected(*selected,
                         *HealthTransport(*selected, browser_edge_origin)) &&
         edge::ReadSelectedSettingsEngine() == selected;
}

// Web Settings gets the P2-01 command set. In particular, the setup check
// returns a boolean. The setup-token creation/rotation family and arbitrary
// broker paths remain available only to their existing native callers.
bool CanFetchFromSettings(const GURL& url,
                          std::string_view method,
                          const base::DictValue& args) {
  if (!url.SchemeIsHTTPOrHTTPS() || url.has_username() || url.has_password() ||
      url.has_query() || url.has_ref()) {
    return false;
  }
  const auto admin = args.FindBool("admin").value_or(false);
  const auto path = url.path();
  if (path == "/api/magician/v2/components/admin-access") {
    return method == "GET" && admin;
  }
  if (path == "/api/magician/v2/skills") {
    return method == "GET" && !admin && !args.Find("body") &&
           args.FindBool("read_session").value_or(true) &&
           !args.FindBool("read_setup").value_or(false);
  }
  return !admin &&
         ((method == "GET" && (path == "/api/magician/v2/media/providers" ||
                               path == "/api/magician/v2/media/preferences")) ||
          (method == "PUT" && path == "/api/magician/v2/media/audio-settings"));
}

bool CanFetchFromSetup(const GURL& url,
                       std::string_view method,
                       const base::DictValue& args) {
  if (url.has_query() || url.has_ref() || url.has_username() ||
      url.has_password()) {
    return false;
  }
  const bool admin = args.FindBool("admin").value_or(false);
  const auto path = url.path();
  if (path == "/api/magician/v2/components/admin-access") {
    return method == "GET" && admin;
  }
  if (path == "/api/magician/v2/setup/bootstrap/verify") {
    return method == "POST" && admin;
  }
  return !admin &&
         ((method == "GET" && (path == "/api/magician/v2/setup/bootstrap" ||
                               path == "/api/magician/v2/components/catalog" ||
                               path == "/api/magician/v2/skills/catalog")) ||
          (method == "POST" && path == "/api/magician/v2/components/plan"));
}

bool CanFetchLanSettingFromRunSetup(const GURL& url,
                                    std::string_view method,
                                    const base::DictValue& args) {
  if (!url.SchemeIsHTTPOrHTTPS() || !IsLoopback(url) ||
      url.path() != "/api/magician/v2/server/settings" || url.has_query() ||
      url.has_ref() || url.has_username() || url.has_password() ||
      args.FindBool("admin").value_or(false) ||
      args.FindBool("read_setup").value_or(false) ||
      !args.FindBool("read_session").value_or(true)) {
    return false;
  }
  if (method == "GET") {
    return !args.contains("body");
  }
  const auto* body = args.FindString("body");
  if (method != "PUT" || !body || body->size() > 256) {
    return false;
  }
  const auto payload = base::JSONReader::ReadDict(*body, base::JSON_PARSE_RFC);
  const auto* reach = payload ? payload->FindDict("device_reach") : nullptr;
  return payload && payload->size() == 1 && reach && reach->size() == 1 &&
         reach->FindBool("lan_enabled").has_value();
}

bool CanFetchFromHud(const GURL& url,
                     std::string_view method,
                     const base::DictValue& args) {
  if (url.has_ref() || url.has_username() || url.has_password() ||
      args.FindBool("admin").value_or(false)) {
    return false;
  }
  constexpr std::string_view kSessions = "/api/magician/v2/chat/sessions";
  constexpr std::string_view kSession = "/api/magician/v2/chat/sessions/";
  const auto path = url.path();
  const bool list = method == "GET" && path == kSessions;
  const bool create = method == "POST" && path == "/api/magician/v2/chat/new";
  if (!list && !create) {
    if (method != "GET" || !path.starts_with(kSession)) {
      return false;
    }
    const auto id = path.substr(kSession.size());
    if (id.empty() || id.size() > 512 || !std::ranges::all_of(id, [](char ch) {
          return base::IsAsciiAlphaNumeric(ch) || ch == '-' || ch == '_';
        })) {
      return false;
    }
  }
  base::DictValue query;
  for (net::QueryIterator it(url); !it.IsAtEnd(); it.Advance()) {
    const auto key = it.GetKey();
    const auto value = it.GetUnescapedValue();
    if (query.contains(key) || value.empty() || value.size() > 512 ||
        std::ranges::any_of(value,
                            [](char ch) { return base::IsAsciiControl(ch); })) {
      return false;
    }
    query.Set(key, value);
  }
  if (!query.contains("ui_thread_id")) {
    return false;
  }
  if (list) {
    return query.size() == 4 && query.FindString("archived") &&
           *query.FindString("archived") == "exclude" &&
           query.FindString("history_lane") &&
           *query.FindString("history_lane") == "personal" &&
           query.FindString("limit") && *query.FindString("limit") == "24";
  }
  if (create) {
    return query.size() == 3 && query.FindString("channel") &&
           *query.FindString("channel") == "web" &&
           query.FindString("channel_address");
  }
  return query.size() == 1;
}

bool CanFetchMacosPairing(const GURL& url,
                          std::string_view method,
                          const base::DictValue& args) {
  if (!url.SchemeIsHTTPOrHTTPS() || !IsLoopback(url) ||
      url.has_query() || url.has_ref() || url.has_username() ||
      url.has_password() || args.FindBool("admin").value_or(false) ||
      args.FindBool("read_setup").value_or(false) ||
      !args.FindBool("read_session").value_or(true)) {
    return false;
  }
  constexpr std::string_view kBase = "/api/magician/v2/apps/macos-pairing";
  auto path = url.path();
  if (!path.starts_with(kBase)) {
    return false;
  }
  path.remove_prefix(kBase.size());
  const auto* body = args.FindString("body");
  if (path.empty()) {
    return method == "GET" && !args.contains("body");
  }
  if (method != "POST" || (body && body->size() > 16 * 1024) ||
      (args.contains("body") && !body)) {
    return false;
  }
  return path == "/setup" || path == "/advance" || path == "/revoke" ||
         path == "/reset/challenge" || path == "/reset";
}

bool CanFetch(SettingsSurface surface,
              const GURL& url,
              std::string_view method,
              const base::DictValue& args) {
  if (surface == SettingsSurface::kRunSetup) {
    return CanFetchLanSettingFromRunSetup(url, method, args);
  }
  if (surface == SettingsSurface::kSetup) {
    return CanFetchFromSetup(url, method, args);
  }
  if (surface == SettingsSurface::kHud) {
    return CanFetchFromHud(url, method, args);
  }
  return (surface == SettingsSurface::kThisMac &&
          CanFetchMacosPairing(url, method, args)) ||
         CanFetchFromSettings(url, method, args);
}

base::DictValue ReadEngineState(const std::optional<GURL>& origin,
                                const GURL& browser_edge_origin,
                                bool already_connected,
                                const base::FilePath& profile_path,
                                const startup::CustodyTicket& custody_ticket) {
  base::DictValue state;
  state.Set("deviceLabel", "Mac");
  state.Set("origin", base::Value());
  state.Set("connected", false);
  state.Set("signedIn", false);
  state.Set("isRemote", false);
  state.Set("remoteFetchReady", false);
  if (!origin) {
    return state;
  }
  const bool remote = !IsLoopback(*origin);
  state.Set("origin", url::Origin::Create(*origin).Serialize());
  state.Set("isRemote", remote);
  const bool packaged_session = IsPackagedCuaDriverEngine(*origin);
  auto transport = packaged_session
                       ? credential::CreateDirectLoopbackUrlSessionTransport(
                             base::Seconds(3))
                       : credential::CreateUrlSessionTransport();
  if (remote && *origin == browser_edge_origin) {
    auto outer = std::make_unique<RemoteSettingsTransport>(*origin);
    if (outer->Ready()) {
      state.Set("remoteFetchReady", true);
      transport = std::move(outer);
    }
  }
  state.Set("connected",
            already_connected || EngineConnected(*origin, *transport));
  if (packaged_session) {
    state.Set("usesPackagedSession", true);
    state.Set("signedIn", ReadPackagedCuaDriverSession(
                              startup::MakeCustodyOwner(profile_path),
                              custody_ticket, *origin)
                              .has_value());
  } else {
    state.Set("signedIn",
              credential::ReadEngineSessionTag(*origin).has_value());
  }
  return state;
}

base::expected<credential::LocalEnrollmentResult, std::string> SignInLocally(
    const GURL& selected,
    std::string_view login_json) {
  const auto facts = runtime::ReadRuntimeFacts();
  if (!facts.config_loads || edge::ReadSelectedSettingsEngine() != selected ||
      !url::Origin::Create(GURL(runtime::EngineBaseUrl(facts.config)))
           .IsSameOriginWith(url::Origin::Create(selected))) {
    return base::unexpected(
        std::string("The selected Magician engine changed during sign-in."));
  }
  bool verified_container = false;
  if (facts.placement() == runtime::Placement::kContainer &&
      facts.config_file_exists &&
      selected.EffectiveIntPort() == facts.config.magician_port &&
      (selected.host() == "127.0.0.1" || selected.host() == "localhost")) {
    const auto tool = runtime::DetectContainerTool();
    const auto program = runtime::ResolveToolProgram(tool);
    if (!program.empty()) {
      runtime::SystemContainerCli cli(tool, program);
      runtime::SystemPortOps ports;
      const auto& name = facts.config.container_name;
      const auto status = runtime::InspectContainer(cli, name);
      verified_container =
          status.has_value() && *status == runtime::ContainerStatus::kRunning &&
          runtime::ManagedContainerDataMount(
              cli, name,
              runtime::ManagedContainerDataDir(facts.config, facts.home)) ==
              runtime::DataMountCheck::kMatches &&
          runtime::CheckRunningContainerPorts(
              cli, facts.config, ports, /*require_verified_ipv4_api=*/true)
              .already_running;
    }
  }
  if (facts.placement() == runtime::Placement::kContainer &&
      !verified_container) {
    return base::unexpected(
        std::string("Could not verify the local Magician container's API."));
  }
  const auto resolve_root = [](const runtime::RuntimeFacts& snapshot) {
    auto env = base::Environment::Create();
    return runtime::RuntimeRootDir(
        [&env](std::string_view key) { return env->GetVar(std::string(key)); },
        snapshot.config, snapshot.home,
        runtime::SupportDirectory(snapshot.home));
  };
  const auto root = resolve_root(facts);
  // Inspect may block. Recheck the selected origin, runtime mode, and
  // mounted notes identity before bypassing the host enrollment endpoint.
  if (edge::ReadSelectedSettingsEngine() != selected) {
    return base::unexpected(
        std::string("The selected Magician engine changed during sign-in."));
  }
  if (verified_container) {
    const auto current = runtime::ReadRuntimeFacts();
    if (!current.config_loads || !current.config_file_exists ||
        current.placement() != runtime::Placement::kContainer ||
        current.config.container_name != facts.config.container_name ||
        current.config.magician_port != facts.config.magician_port ||
        runtime::ManagedContainerDataDir(current.config, current.home) !=
            runtime::ManagedContainerDataDir(facts.config, facts.home) ||
        resolve_root(current) != root) {
      return base::unexpected(
          std::string("The selected Magician runtime changed during sign-in."));
    }
  }
  return runtime::SignInOverSetupSocket(root, selected.spec(), login_json,
                                        verified_container);
}

// Preserve the native review generation exactly across the JavaScript bridge.
bool NormalizeAndroidTargetGenerations(std::string_view body,
                                       base::DictValue& reply) {
  constexpr std::array<std::string_view, 1> kReplyFields = {"targets"};
  constexpr auto kTargetFields = std::to_array<std::string_view>({
      "principal",
      "workspace",
      "target_ref",
      "device_label",
      "automation_identity_digest",
      "owner_app_package",
      "app_version_code",
      "app_signing_sha256",
      "apk_sha256",
      "attestation_root_sha256",
      "attestation_security_level",
      "attestation_policy_digest",
      "paired_at_ms",
      "last_seen_ms",
      "review_generation",
      "reviewed_actions",
      "reviewed_packages",
  });
  std::array<std::string_view, kReplyFields.size()> fields{};
  auto* targets = reply.FindList("targets");
  if (!targets ||
      !apps_owner::ReadClosedObjectTokens(body, kReplyFields, fields)) {
    return false;
  }
  const auto raw_targets =
      apps_owner::ReadObjectArrayTokens(fields[0], targets->size());
  if (!raw_targets || raw_targets->size() != targets->size()) {
    return false;
  }
  for (size_t index = 0; index < targets->size(); ++index) {
    std::array<std::string_view, kTargetFields.size()> raw{};
    auto* target = (*targets)[index].GetIfDict();
    uint64_t generation = 0;
    if (!target ||
        !apps_owner::ReadClosedObjectTokens((*raw_targets)[index],
                                            kTargetFields, raw) ||
        !base::StringToUint64(raw[14], &generation)) {
      return false;
    }
    target->Set("review_generation", base::NumberToString(generation));
  }
  return true;
}

base::DictValue RunAndroidEnrollment(
    apps_owner::AndroidEnrollmentControl operation,
    const base::DictValue& args,
    const std::optional<GURL>& selected) {
  if (!selected || !IsLoopback(*selected) ||
      !url::Origin::Create(*selected).IsSameOriginWith(
          GURL(*args.FindString("origin")))) {
    return SettingsUiError(kEngineUnavailable);
  }
  const auto origin = credential::ParseApiOrigin(selected->spec());
  if (!origin) {
    return SettingsUiError(kEngineUnavailable);
  }
  const auto argument = [&](std::string_view name) -> std::string_view {
    const auto* value = args.FindString(name);
    return value ? std::string_view(*value) : std::string_view();
  };
  auto prepared = apps_owner::PrepareAndroidEnrollmentRequest(
      operation, argument("trustMode"), argument("connectionMode"),
      argument("enrollmentId"));
  if (!prepared) {
    return SettingsUiError("Android owner authorization could not be prepared");
  }
  if (edge::ReadSelectedSettingsEngine() != selected) {
    return SettingsUiError(kEngineUnavailable);
  }
  auto sessions = credential::CreateLoginKeychain();
  auto transport = credential::CreateUrlSessionTransport(/*direct=*/true);
  const auto response = credential::FetchAndroidOwner(*origin, prepared->route,
                                                      std::move(prepared->body),
                                                      *sessions, *transport);
  if (!response) {
    return SettingsUiError(response.error());
  }
  if (edge::ReadSelectedSettingsEngine() != selected) {
    return SettingsUiError(kEngineUnavailable);
  }
  if (response->status == 401) {
    return SettingsUiError("Sign in to the Magican server on this Mac first");
  }
  if (response->status == 403) {
    return SettingsUiError("Verify the Android owner identity on this Mac first");
  }
  if (response->status >= 300) {
    return SettingsUiError(
        "The Android owner request did not finish. Review the owner status and "
        "retry it.");
  }
  auto reply = base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
  if (reply &&
      operation == apps_owner::AndroidEnrollmentControl::kListTargets &&
      !NormalizeAndroidTargetGenerations(response->body, *reply)) {
    reply.reset();
  }
  return reply ? base::DictValue().Set("ok", true).Set("reply", std::move(*reply))
               : SettingsUiError("Magican returned an invalid Android owner reply");
}

base::DictValue RunAndroidAuthority(apps_owner::AndroidAuthorityControl action,
                                    const base::DictValue& args,
                                    const std::optional<GURL>& selected) {
  if (!selected || !IsLoopback(*selected) ||
      !url::Origin::Create(*selected).IsSameOriginWith(
          GURL(*args.FindString("origin")))) {
    return SettingsUiError(kEngineUnavailable);
  }
  const auto origin = credential::ParseApiOrigin(selected->spec());
  if (!origin) {
    return SettingsUiError(kEngineUnavailable);
  }
  const auto scope_current = [&] {
    return edge::ReadSelectedSettingsEngine() == selected;
  };
  // Match Desktop's authenticated engine request in addition to the
  // typed owner envelope. The transport cannot follow redirects or proxies.
  auto sessions = credential::CreateLoginKeychain();
  auto transport = credential::CreateUrlSessionTransport(/*direct=*/true);
  return apps_owner::RunAndroidAuthorityControl(
      action, args, url::Origin::Create(*selected).Serialize(), scope_current,
      [&](apps_owner::SignedAndroidEnrollmentRequest request)
          -> base::expected<std::string, std::string> {
        if (!scope_current()) {
          return base::unexpected(std::string(kEngineUnavailable));
        }
        auto response = credential::FetchAndroidOwner(*origin, request.route,
                                                      std::move(request.body),
                                                      *sessions, *transport);
        if (!scope_current()) {
          return base::unexpected(std::string(kEngineUnavailable));
        }
        if (!response) {
          return base::unexpected(response.error());
        }
        if (response->status == 401) {
          return base::unexpected(
              std::string("Sign in to the Magican server on this Mac first."));
        }
        if (response->status == 409) {
          const auto diagnostic =
              base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
          const auto* code =
              diagnostic ? diagnostic->FindString("error") : nullptr;
          if (code &&
              *code == "android_owner_recovery_requires_matching_pairing") {
            return base::unexpected(
                std::string("Magican could not restore the paired phones from "
                            "these records. The recovery remains pending."));
          }
        }
        if (response->status >= 300) {
          return base::unexpected(std::string(
              "Magican could not complete the Android authority request."));
        }
        return base::ok(std::move(response->body));
      });
}

base::DictValue PerformCuaDriverSetup(
    Command command,
    base::FunctionRef<bool()> session_current) {
  if (command == Command::kCuaDriverInstall) {
    const auto installed = InstallPinnedCuaDriver(session_current);
    return installed ? base::DictValue().Set("ok", true)
                     : SettingsUiError(installed.error());
  }
  const auto permissions = CheckCuaDriverPermissions(
      command == Command::kCuaDriverGrant, session_current);
  if (!permissions) {
    return SettingsUiError(permissions.error());
  }
  return base::DictValue()
      .Set("ok", true)
      .Set("accessibility", permissions->accessibility)
      .Set("screen_recording", permissions->screen_recording);
}

base::DictValue RunCuaDriverSetup(
    Command command,
    const base::DictValue& args,
    const std::optional<GURL>& selected,
    const GURL& browser_edge_origin,
    const base::FilePath& profile_path,
    const startup::CustodyTicket& custody_ticket) {
  if (!selected ||
      !url::Origin::Create(*selected).IsSameOriginWith(
          GURL(*args.FindString("origin")))) {
    return SettingsUiError("The selected Magican server changed.");
  }
  if (IsPackagedCuaDriverEngine(*selected)) {
    const auto owner = startup::MakeCustodyOwner(profile_path);
    const auto session =
        ReadPackagedCuaDriverSession(owner, custody_ticket, *selected);
    if (!session) {
      return SettingsUiError(
          "Sign in to the selected server in Magican Browser.");
    }
    const auto same_session = [&] {
      const auto current =
          ReadPackagedCuaDriverSession(owner, custody_ticket, *selected);
      return current && session->Matches(*current);
    };
    auto transport =
        credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(3));
    const auto scope =
        startup::VerifyCustodySession(session->custody, *transport);
    if (!scope || !same_session()) {
      return SettingsUiError(
          "The selected server did not confirm your session.");
    }
    const auto session_current = [&] {
      return same_session() &&
             startup::VerifyCustodySession(session->custody, *transport) ==
                 scope &&
             same_session();
    };
    return PerformCuaDriverSetup(command, session_current);
  }
  const auto tag = credential::ReadEngineSessionTag(*selected);
  auto session_current = [&] {
    return tag && edge::ReadSelectedSettingsEngine() == selected &&
           credential::ReadEngineSessionTag(*selected) == tag;
  };
  if (!session_current()) {
    return SettingsUiError("Sign in to the selected server in Magican Browser.");
  }
  auto tcc = credential::CreateMacTccStatus();
  auto sessions = credential::CreateLoginKeychain();
  auto transport = HealthTransport(*selected, browser_edge_origin);
  const auto result = DecodeServiceReply(credential::HandleCredentialRequest(
      base::DictValue()
          .Set("op", "fetch")
          .Set("method", "GET")
          .Set("read_session", true)
          .Set("origin", url::Origin::Create(*selected).Serialize())
          .Set("url", selected->Resolve("/api/magician/v2/auth/session").spec()),
      *sessions, *transport, *tcc));
  const auto* body = result.FindString("body");
  const auto session =
      body ? base::JSONReader::ReadDict(*body, base::JSON_PARSE_RFC)
           : std::nullopt;
  if (!result.FindBool("ok").value_or(false) ||
      result.FindInt("status") != 200 || !session ||
      !session->FindString("principal") || !session->FindString("workspace") ||
      !session_current()) {
    return SettingsUiError("The selected server did not confirm your session.");
  }

  return PerformCuaDriverSetup(command, session_current);
}

base::DictValue RunBlocking(Command command,
                            base::DictValue args,
                            GURL browser_edge_origin,
                            GURL caller_origin,
                            SettingsSurface surface,
                            base::FilePath profile_path,
                            startup::CustodyTicket custody_ticket) {
  if (command == Command::kAndroidBootstrapStatus) {
    return apps_owner::ReadAndroidBootstrapOffer();
  }
  if (command == Command::kAndroidBootstrapBegin) {
    return apps_owner::BeginAndroidBootstrapApproval(args);
  }
  if (command == Command::kAndroidBootstrapConfirm) {
    return apps_owner::ConfirmAndroidBootstrapApproval(args);
  }
  if (command == Command::kAndroidAuthorityStatus) {
    return apps_owner::ReadAndroidAuthoritySettings();
  }
  if (IsMacosPairingCommand(command)) {
    switch (command) {
      case Command::kMacosPairingStatus:
        return apps_owner::ReadMacosPairingSettings();
      case Command::kMacosPairingBegin:
        return apps_owner::BeginMacosPairingIdentityApproval();
      case Command::kMacosPairingApprove:
        return apps_owner::ApproveMacosPairingSettings(args);
      case Command::kMacosPairingRevoke:
        return apps_owner::RevokeMacosPairingSettings();
      case Command::kMacosPairingReset:
        return apps_owner::ResetMacosPairingSettings(args);
      default:
        return SettingsUiError(kBadArguments);
    }
  }
  const auto selected = edge::ReadSelectedSettingsEngine();
  if (IsCuaDriverSetup(command)) {
    return RunCuaDriverSetup(command, args, selected, browser_edge_origin,
                             profile_path, custody_ticket);
  }
  if (IsSetupTokenChange(command)) {
    const auto selected_origin =
        selected ? credential::ParseApiOrigin(selected->spec()) : std::nullopt;
    const auto expected_origin =
        credential::ParseApiOrigin(*args.FindString("origin"));
    if (!selected_origin || selected_origin != expected_origin) {
      return SettingsUiError("The selected Magican server changed.");
    }
    const std::string account =
        credential::SetupKeychainAccount(*selected_origin);
    if (account.empty()) {
      return SettingsUiError(kBadArguments);
    }
    bool changed;
    if (command == Command::kSetupTokenSave) {
      auto encoded = base::WriteJson(
          base::DictValue()
              .Set("origin", credential::CanonicalEdgeOrigin(*selected_origin))
              .Set("token", *args.FindString("token")));
      if (!encoded) {
        return SettingsUiError(kBadArguments);
      }
      changed = credential::StoreSecret(credential::kSetupAdminService, account,
                                        *encoded, /*allow_ui=*/true);
      std::ranges::fill(*encoded, '\0');
    } else {
      changed = credential::DeleteSecret(credential::kSetupAdminService, account,
                                         /*allow_ui=*/true, /*missing_ok=*/true);
    }
    return changed
               ? base::DictValue().Set("ok", true)
               : SettingsUiError(
                     "Could not change this server's setup token in Keychain.");
  }
  if (const auto enrollment = AndroidEnrollmentCommand(command)) {
    if (*enrollment == apps_owner::AndroidEnrollmentControl::kCancel) {
      const auto origin = url::Origin::Create(GURL(*args.FindString("origin")));
      return apps_owner::RunAndroidEnrollmentCancellation(
          origin.Serialize(), *args.FindString("enrollmentId"),
          [&] { return RunAndroidEnrollment(*enrollment, args, selected); });
    }
    return RunAndroidEnrollment(*enrollment, args, selected);
  }
  if (const auto authority = AndroidAuthorityCommand(command)) {
    return RunAndroidAuthority(*authority, args, selected);
  }
  if (command == Command::kEngineSignIn) {
    if (!selected || !IsLoopback(*selected) ||
        !url::Origin::Create(*selected).IsSameOriginWith(caller_origin)) {
      return SettingsUiError(kEngineUnavailable).Set("useWebLogin", true);
    }
    const auto origin = credential::ParseApiOrigin(selected->spec());
    auto body = base::WriteJson(args);
    if (!origin || !body) {
      return SettingsUiError(kBadArguments);
    }
    auto sessions = credential::CreateLoginKeychain();
    auto transport = credential::CreateUrlSessionTransport(/*direct=*/true);
    return DecodeServiceReply(credential::HandleLocalEngineSignIn(
        *origin, std::move(*body), *sessions, *transport,
        base::BindOnce(&SignInLocally, *selected)));
  }
  const bool connected_caller =
      !caller_origin.is_empty() && !IsUiOriginOverride(caller_origin);
  if (connected_caller && !IsConnectedSettingsOrigin(caller_origin, selected,
                                                     browser_edge_origin)) {
    return SettingsUiError(kUnavailable);
  }
  if (const auto store_command = LocalCommand(command)) {
    return selected ? RunLocalStateCommand(*store_command, profile_path,
                                           *selected, args)
                    : SettingsUiError(kEngineUnavailable);
  }
  if (command == Command::kOpenThisMacSettings) {
    return base::DictValue().Set("ok", true).Set("origin", kSettingsUrl);
  }
  if (command == Command::kGetEdgeClientStatus) {
    return base::DictValue().Set("ok", true);
  }
  if (command == Command::kSettingsGet || command == Command::kSettingsSet) {
    args.Set("op", command == Command::kSettingsGet ? "get" : "set");
    const auto json = base::WriteJson(args);
    return json ? DecodeServiceReply(settings::HandleSettingsServiceRequest(
                      settings::SettingsConfigPath(), *json))
                : SettingsUiError(kBadArguments);
  }
  auto transport = credential::CreateUrlSessionTransport();
  if (command == Command::kCredentialStatus) {
    args.Set("op", "status");
  } else {
    if (command == Command::kGetSelectedEngineState) {
      return ReadEngineState(selected, browser_edge_origin, connected_caller,
                             profile_path, custody_ticket);
    }
    if (command == Command::kOpenSharedSettings ||
        command == Command::kOpenSkillsEnvironment) {
      if (!selected ||
          (!connected_caller &&
           !EngineConnected(
               *selected, *HealthTransport(*selected, browser_edge_origin)))) {
        return SettingsUiError(kEngineUnavailable);
      }
      // Resolve the UI separately from the engine port used for health.
      GURL page = SharedSettingsPageUrl(*selected);
      if (command == Command::kOpenSkillsEnvironment) {
        GURL::Replacements destination;
        destination.SetPathStr("/skills");
        destination.SetQueryStr("tab=environment");
        page = page.ReplaceComponents(destination);
      }
      return base::DictValue()
          .Set("ok", true)
          .Set("origin", page.spec());
    }
    if (!selected) {
      return SettingsUiError(kEngineUnavailable);
    }
    const auto pin = url::Origin::Create(*selected);
    if (const auto* hint = args.Find("origin")) {
      if (!hint->is_string() ||
          !pin.IsSameOriginWith(GURL(hint->GetString()))) {
        return SettingsUiError(kBadArguments);
      }
    }
    if (command == Command::kCredentialFetch) {
      const GURL target(*args.FindString("url"));
      if (!target.is_valid() || target.spec().size() > 4096 ||
          !pin.IsSameOriginWith(target) ||
          !CanFetch(surface, target, *args.FindString("method"), args)) {
        return SettingsUiError(
            "This request is unavailable in Magican Settings");
      }
      if (!IsLoopback(*selected)) {
        if (args.contains("read_session") && !args.FindBool("read_session")) {
          return SettingsUiError(kBadArguments);
        }
        if (*selected != browser_edge_origin ||
            surface == SettingsSurface::kSetup ||
            surface == SettingsSurface::kHud) {
          return SettingsUiError(kRemoteUnavailable);
        }
        transport = std::make_unique<RemoteSettingsTransport>(*selected);
        // A saved engine session is required on the remote path. Callers may
        // still choose their existing setup-admin header on the fixed probe.
        args.Set("read_session", true);
      }
      if (surface == SettingsSurface::kThisMac &&
          CanFetchMacosPairing(target, *args.FindString("method"), args)) {
        transport = credential::CreateUrlSessionTransport(/*direct=*/true);
      }
      args.Set("url", target.spec());
      args.Set("op", "fetch");
    } else {
      args.Set("op", "authorize");
    }
    args.Set("origin", pin.Serialize());
  }
  const auto json = base::WriteJson(args);
  if (!json || json->size() > credential::kMaxRequestFrameBytes) {
    return SettingsUiError(kBadArguments);
  }
  auto sessions = credential::CreateLoginKeychain();
  auto tcc = credential::CreateMacTccStatus();
  return DecodeServiceReply(
      credential::HandleCredentialPayload(*json, *sessions, *transport, *tcc));
}

struct PendingOperations {
  size_t normal = 0;
  bool authorization = false;
};

PendingOperations& Pending() {
  static PendingOperations operations;
  return operations;
}

void Finish(bool authorization, SettingsReply reply, base::DictValue result) {
  if (authorization) {
    Pending().authorization = false;
  } else {
    --Pending().normal;
  }
  std::move(reply).Run(std::move(result));
}

class PackagedLoginDocument
    : public content::DocumentUserData<PackagedLoginDocument> {
 public:
  ~PackagedLoginDocument() override { live->data.store(false); }

  const scoped_refptr<startup::CustodyLiveness> live =
      base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);

 private:
  friend class content::DocumentUserData<PackagedLoginDocument>;
  explicit PackagedLoginDocument(content::RenderFrameHost* frame)
      : DocumentUserData(frame) {}

  DOCUMENT_USER_DATA_KEY_DECL();
};

DOCUMENT_USER_DATA_KEY_IMPL(PackagedLoginDocument);

struct PreparedLogin {
  base::DictValue response;
  std::optional<startup::CustodySession> session = std::nullopt;
};

void DiscardPreparedLogin(PreparedLogin login) {
  if (auto* body = login.response.FindString("body")) {
    std::ranges::fill(*body, '\0');
  }
  if (login.session) {
    auto transport =
        credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(3));
    startup::LogoutCustodySession(*login.session, *transport);
  }
}

PreparedLogin PreparePackagedLogin(base::DictValue args,
                                   startup::CustodyTicket ticket,
                                   uint64_t route_revision) {
  auto route = edge::ReadSelectedSettingsEngineRoute();
  if (!ticket.current() || !route || route->revision != route_revision ||
      !url::Origin::Create(route->url)
           .IsSameOriginWith(GURL(chrome::kMagicianEngineOrigin))) {
    std::ranges::fill(*args.FindString("password"), '\0');
    return {SettingsUiError("The selected Magician server changed.")};
  }
  const auto origin = credential::ParseApiOrigin(route->url.spec());
  auto body = base::WriteJson(args);
  std::ranges::fill(*args.FindString("password"), '\0');
  if (!origin || !body) {
    return {SettingsUiError(kBadArguments)};
  }
  auto sessions = credential::CreateLoginKeychain();
  auto transport = credential::CreateDirectLoopbackFetchTransport();
  auto wire = credential::HandleLocalEngineSignIn(
      *origin, std::move(*body), *sessions, *transport,
      base::BindOnce(&SignInLocally, route->url));
  PreparedLogin login{DecodeServiceReply(wire)};
  std::ranges::fill(wire, '\0');
  // The engine answers a new session with 201 Created; older engines use 200.
  const int status = login.response.FindInt("status").value_or(0);
  if (!login.response.FindBool("ok").value_or(false) || status < 200 ||
      status > 299) {
    return login;
  }
  auto* login_body = login.response.FindString("body");
  startup::Scope scope;
  auto session =
      login_body ? startup::ParseCustodyLogin(route->url, *login_body, &scope)
                 : std::nullopt;
  if (session && ticket.current() &&
      startup::VerifyCustodySession(*session, *transport) == scope) {
    return {std::move(login.response), std::move(session)};
  }
  DiscardPreparedLogin({std::move(login.response), std::move(session)});
  return {SettingsUiError("Magician could not verify the new sign-in.")};
}

PreparedLogin CommitPackagedLogin(startup::CustodyOwner owner,
                                  startup::CustodyTicket ticket,
                                  uint64_t route_revision,
                                  PreparedLogin login) {
  if (startup::ActivateCustody(owner, ticket, *login.session, route_revision) ==
      startup::CustodyResult::kReady) {
    return login;
  }
  DiscardPreparedLogin(std::move(login));
  return {SettingsUiError(
      "Magican could not save this sign-in. Sign in again to reconnect.")};
}

bool IsCurrentPackagedLogin(content::RenderFrameHost* frame) {
  if (!frame || !IsActiveRegularPrimaryFrame(*frame)) {
    return false;
  }
  const auto& url = frame->GetLastCommittedURL();
  return chrome::IsPackagedMagicanUiUrl(url) &&
         (url.path() == "/login" || url.path() == "/login/");
}

void FinishPreparedPackagedLogin(content::WeakDocumentPtr document,
                                 startup::CustodyOwner owner,
                                 startup::CustodyTicket ticket,
                                 uint64_t route_revision,
                                 SettingsReply reply,
                                 PreparedLogin login) {
  auto* frame = document.AsRenderFrameHostIfValid();
  if (!ticket.current() || !IsCurrentPackagedLogin(frame)) {
    // The logout transport waits on a WaitableEvent for its response.
    base::ThreadPool::PostTask(
        FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
        base::BindOnce(&DiscardPreparedLogin, std::move(login)));
    Finish(false, std::move(reply), SettingsUiError("Sign-in was superseded."));
    return;
  }
  const uintptr_t key = reinterpret_cast<uintptr_t>(
      Profile::FromBrowserContext(frame->GetBrowserContext()));
  if (!login.session) {
    if (startup::GetStartupSession().acquisition_state(key) ==
        startup::StartupSession::AcquisitionState::kConnecting) {
      startup::GetStartupSession().SetAcquisitionState(
          key, startup::StartupSession::AcquisitionState::kSignIn);
    }
    Finish(false, std::move(reply), std::move(login.response));
    return;
  }
  startup::GetStartupSession().Touch(key, owner.stable_id);
  startup::GetStartupSession().FenceNativeCredentials(key);
  startup::GetStartupSession().SetAcquisitionState(
      key, startup::StartupSession::AcquisitionState::kConnecting);
  auto replies = base::SplitOnceCallback(std::move(reply));
  auto worker = startup::CustodyTaskRunner(owner);
  if (!worker->PostTaskAndReplyWithResult(
          FROM_HERE,
          base::BindOnce(&CommitPackagedLogin, owner, ticket, route_revision,
                         std::move(login)),
          base::BindOnce(
              [](uintptr_t key, startup::CustodyOwner owner,
                 startup::CustodyTicket ticket,
                 content::WeakDocumentPtr document, uint64_t route_revision,
                 SettingsReply reply, PreparedLogin login) {
                if (!ticket.current() ||
                    !IsCurrentPackagedLogin(
                        document.AsRenderFrameHostIfValid()) ||
                    settings::EngineRouteRevision() != route_revision) {
                  if (login.session) {
                    startup::CustodyTaskRunner(owner)->PostTask(
                        FROM_HERE,
                        base::BindOnce(
                            [](startup::CustodyOwner owner,
                               PreparedLogin discarded) {
                              startup::DiscardCustodyRecord(
                                  owner, discarded.session->record());
                              DiscardPreparedLogin(std::move(discarded));
                            },
                            owner, std::move(login)));
                  }
                  if (ticket.revision->data.load() == ticket.observed &&
                      startup::GetStartupSession().MatchesProfile(
                          key, owner.stable_id)) {
                    startup::GetStartupSession().SetAcquisitionState(
                        key,
                        startup::StartupSession::AcquisitionState::kSignIn);
                  }
                  Finish(false, std::move(reply),
                         SettingsUiError("Sign-in was superseded."));
                  return;
                }
                startup::GetStartupSession().SetAcquisitionState(
                    key,
                    login.session
                        ? startup::StartupSession::AcquisitionState::kIdle
                        : startup::StartupSession::AcquisitionState::kSignIn);
                Finish(false, std::move(reply), std::move(login.response));
              },
              key, owner, ticket, std::move(document), route_revision,
              std::move(replies.first)))) {
    startup::GetStartupSession().SetAcquisitionState(
        key, startup::StartupSession::AcquisitionState::kSignIn);
    Finish(false, std::move(replies.second), SettingsUiError(kUnavailable));
  }
}

void StartPackagedLogin(content::RenderFrameHost& frame,
                        base::DictValue args,
                        SettingsReply reply) {
  auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
  auto owner = startup::MakeCustodyOwner(profile->GetPath());
  startup::ObservePackagedRoute(owner, reinterpret_cast<uintptr_t>(profile));
  auto ticket = startup::BeginCustodyChange(owner);
  ticket.document =
      PackagedLoginDocument::GetOrCreateForCurrentDocument(&frame)->live;
  const uint64_t revision = settings::EngineRouteRevision();
  auto replies = base::SplitOnceCallback(std::move(reply));
  // The sign-in transport waits on a WaitableEvent for its response.
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&PreparePackagedLogin, std::move(args), ticket,
                         revision),
          base::BindOnce(&FinishPreparedPackagedLogin,
                         frame.GetWeakDocumentPtr(), owner, ticket, revision,
                         std::move(replies.first)))) {
    Finish(false, std::move(replies.second), SettingsUiError(kUnavailable));
  }
}

base::DictValue OpenSettings(
    content::RenderFrameHost& frame,
    GURL url,
    std::string_view section,
    WindowOpenDisposition disposition = WindowOpenDisposition::kCurrentTab) {
  if (!section.empty()) {
    GURL::Replacements replace;
    replace.SetRefStr(section);
    url = url.ReplaceComponents(replace);
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  content::OpenURLParams params(url, content::Referrer(), disposition,
                                ui::PAGE_TRANSITION_LINK,
                                /*is_renderer_initiated=*/false);
  if (!contents->OpenURL(params, /*navigation_handle_callback=*/{})) {
    return SettingsUiError(kUnavailable);
  }
  return base::DictValue().Set("ok", true);
}

void OpenSettingsIfCurrent(content::WeakDocumentPtr document,
                           std::string section,
                           SettingsReply reply,
                           base::DictValue result) {
  auto* frame = document.AsRenderFrameHostIfValid();
  if (!frame || !IsActiveRegularPrimaryFrame(*frame) ||
      (!IsLocalSettingsUrl(frame->GetLastCommittedURL()) &&
       !IsServerSettingsUrl(frame->GetLastCommittedURL()))) {
    std::move(reply).Run(SettingsUiError(kUnavailable));
    return;
  }
  // kOpenSharedSettings stores the packaged or hosted /settings page.
  // kOpenThisMacSettings stores chrome://magican-settings/. The section
  // is this page's ref.
  const auto* origin = result.FindString("origin");
  if (!origin) {
    std::move(reply).Run(std::move(result));
    return;
  }
  std::move(reply).Run(OpenSettings(*frame, GURL(*origin), section));
}

GURL EnrolledEdgeOrigin(const edge::EdgeService::Status& status) {
  return status.owner && status.enrolled && !status.working ? status.origin
                                                            : GURL();
}

edge::EdgeService::Status EdgeStatusForFrame(content::RenderFrameHost& frame) {
  auto& profile = *Profile::FromBrowserContext(frame.GetBrowserContext());
  auto* service = edge::GetEdgeSettingsService(profile);
  return service ? service->GetStatus() : edge::EdgeService::Status{};
}

void ReplyEdgeStatusIfCurrent(content::WeakDocumentPtr document,
                              SettingsReply reply,
                              base::DictValue result) {
  auto* frame = document.AsRenderFrameHostIfValid();
  if (!frame || !IsActiveRegularPrimaryFrame(*frame) ||
      !IsServerSettingsUrl(frame->GetLastCommittedURL())) {
    std::move(reply).Run(SettingsUiError(kUnavailable));
    return;
  }
  if (result.FindBool("ok").value_or(false)) {
    result = edge::GetPublicEdgeStatus(
        *Profile::FromBrowserContext(frame->GetBrowserContext()));
  }
  std::move(reply).Run(std::move(result));
}

bool IsEdgeAction(Command command) {
  return command == Command::kEnrollEdgeClient ||
         command == Command::kRevokeEdgeClient ||
         command == Command::kRetryEdgeClient ||
         command == Command::kSetEdgeBrowserControl;
}

base::DictValue RunEdgeAction(content::RenderFrameHost& frame,
                              Command command,
                              const GURL& origin,
                              const std::string& expected_workspace,
                              const std::string& expected_device,
                              std::optional<bool> allowed) {
  auto& profile = *Profile::FromBrowserContext(frame.GetBrowserContext());
  auto* service = edge::GetEdgeSettingsService(profile);
  const auto status =
      service ? service->GetStatus() : edge::EdgeService::Status{};
  if (!status.owner || status.origin != origin || status.working ||
      status.confirmation_pending) {
    return SettingsUiError("Edge is unavailable or busy in Magican");
  }
  if (command == Command::kSetEdgeBrowserControl) {
    if (!allowed || !status.enrolled ||
        !service->SetRemoteBrowserControlAllowed(expected_workspace,
                                                 expected_device, *allowed)) {
      return SettingsUiError("The selected Edge pairing changed");
    }
    return base::DictValue().Set("ok", true);
  }
  if (command == Command::kEnrollEdgeClient) {
    const auto devices = service->GetEnrollmentSettingsUrl();
    if (status.enrolled || !devices.is_valid()) {
      return SettingsUiError("Edge enrollment is unavailable");
    }
    return OpenSettings(frame, devices, {},
                        WindowOpenDisposition::kNewForegroundTab);
  }
  if (command == Command::kRevokeEdgeClient) {
    if (!status.enrolled) {
      return SettingsUiError("This browser is not enrolled");
    }
    service->RevokeEnrollment();
  } else {
    service->RetryCredentials();
  }
  return base::DictValue().Set("ok", true);
}

void FinishEdgeAction(content::WeakDocumentPtr document,
                      Command command,
                      GURL origin,
                      std::string expected_workspace,
                      std::string expected_device,
                      std::optional<bool> allowed,
                      SettingsReply reply,
                      bool engine_current) {
  auto* frame = document.AsRenderFrameHostIfValid();
  if (!engine_current || !frame || !IsActiveRegularPrimaryFrame(*frame) ||
      (!IsLocalSettingsUrl(frame->GetLastCommittedURL()) &&
       !IsServerSettingsUrl(frame->GetLastCommittedURL()))) {
    Finish(false, std::move(reply), SettingsUiError(kRemoteUnavailable));
    return;
  }
  Finish(false, std::move(reply),
         RunEdgeAction(*frame, command, origin, expected_workspace,
                       expected_device, allowed));
}

BrowserWindowInterface* PackagedAppTabWindow(content::RenderFrameHost& frame) {
  if (!IsActiveRegularPrimaryFrame(frame) || !frame.GetWebUI() ||
      frame.IsErrorDocument() ||
      !chrome::IsPackagedMagicanUiUrl(frame.GetLastCommittedURL()) ||
      !frame.GetLastCommittedOrigin().IsSameOriginWith(
          frame.GetLastCommittedURL())) {
    return nullptr;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  return contents ? GlobalBrowserCollection::GetInstance()->FindBrowserWithTab(
                        contents)
                  : nullptr;
}

BrowserWindowInterface* PackagedWorkspaceWindow(
    content::RenderFrameHost& frame) {
  auto* window = PackagedAppTabWindow(frame);
  // Keep a tagged document out of the legacy Settings bridge even when the
  // workspace session has not been issued or its feature is unavailable.
  return window && startup::RequiresWorkspaceWindowSession(*window)
             ? window
             : nullptr;
}

BrowserWindowInterface* ReadyPackagedWorkspaceWindow(
    content::RenderFrameHost& frame) {
  auto* window = PackagedWorkspaceWindow(frame);
  if (!window || window->IsDeleteScheduled() ||
      !base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces)) {
    return nullptr;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  return contents->GetController().GetPendingEntry() ? nullptr : window;
}

BrowserWindowInterface* HostedProductOwner(content::RenderFrameHost& frame) {
  if (composer::IsProfileComposerPanel(frame)) {
    return composer::PanelWorkspaceOwner(frame);
  }
  if (auto* window = composer::HostedComposerWindow(frame)) {
    return window;
  }
  return startup::WorkspaceHostedViewOwner(frame);
}

std::optional<base::UnguessableToken> ProductWindowKey(
    const BrowserWindowInterface* window) {
  const auto* init = window ? BrowserInitState::From(window) : nullptr;
  if (!init) {
    return std::nullopt;
  }
  return init->magican_paired_product_key().is_empty()
             ? init->magican_workspace_session_key()
             : init->magican_paired_product_key();
}

class HostedWorkspaceDocument
    : public content::DocumentUserData<HostedWorkspaceDocument>,
      public content::WebContentsObserver {
 public:
  ~HostedWorkspaceDocument() override { RetireRequests(); }

  scoped_refptr<startup::CustodyLiveness> RequestLifetime() {
    if (!requests_) {
      requests_ =
          base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);
    }
    return requests_;
  }

  bool Current(content::RenderFrameHost& frame) const {
    if (registration_retired_ || !IsHostedWorkspaceProductFrame(frame) ||
        frame.GetLastCommittedURL().GetWithoutRef() != url) {
      return false;
    }
    auto* contents = content::WebContents::FromRenderFrameHost(&frame);
    if (!contents || contents->GetController().GetPendingEntry()) {
      return false;
    }
    auto* current = HostedProductOwner(frame);
    return current && current == owner.get() && !current->IsDeleteScheduled() &&
           current->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
           current->GetProfile() == contents->GetBrowserContext() &&
           ProductWindowKey(current) == key_;
  }

  const base::WeakPtr<BrowserWindowInterface> owner;
  const GURL url;

 private:
  friend class content::DocumentUserData<HostedWorkspaceDocument>;
  HostedWorkspaceDocument(content::RenderFrameHost* frame,
                          BrowserWindowInterface& window)
      : DocumentUserData(frame),
        WebContentsObserver(content::WebContents::FromRenderFrameHost(frame)),
        owner(window.GetWeakPtr()),
        url(frame->GetLastCommittedURL().GetWithoutRef()),
        key_(ProductWindowKey(&window)),
        hosted_view_retirement_(startup::ObserveWorkspaceHostedViewRetirement(
            *web_contents(),
            base::BindRepeating(
                [](HostedWorkspaceDocument* document) {
                  document->registration_retired_ = true;
                  document->RetireRequests();
                },
                base::Unretained(this)))),
        close_(window.RegisterBrowserDidClose(base::BindRepeating(
            [](HostedWorkspaceDocument* document, BrowserWindowInterface*) {
              document->RetireRequests();
            },
            base::Unretained(this)))),
        no_ai_(magican::ObserveNoAiTabChanges(base::BindRepeating(
            [](HostedWorkspaceDocument* document,
               base::WeakPtr<content::WebContents> contents) {
              if (contents && contents.get() == document->web_contents() &&
                  magican::NoAiTab(contents.get())) {
                document->RetireRequests();
              }
            },
            base::Unretained(this)))) {}

  void RetireRequests() {
    if (requests_) {
      requests_->data.store(false);
      requests_.reset();
    }
  }

  void DidStartNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame()) {
      RetireRequests();
    }
  }

  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame() && navigation->HasCommitted() &&
        navigation->GetURL().GetWithoutRef() != url) {
      RetireRequests();
    }
  }

  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility != content::Visibility::VISIBLE) {
      RetireRequests();
    }
  }

  void WebContentsDestroyed() override { RetireRequests(); }

  const std::optional<base::UnguessableToken> key_;
  base::CallbackListSubscription hosted_view_retirement_;
  base::CallbackListSubscription close_;
  base::CallbackListSubscription no_ai_;
  scoped_refptr<startup::CustodyLiveness> requests_;
  bool registration_retired_ = false;

  DOCUMENT_USER_DATA_KEY_DECL();
};

DOCUMENT_USER_DATA_KEY_IMPL(HostedWorkspaceDocument);

bool CanReadHostedProduct(content::RenderFrameHost& frame,
                          const HostedWorkspaceDocument& document,
                          bool identity_probe = false) {
  if (!document.Current(frame) ||
      !base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces)) {
    return false;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  return !magican::NoAiTab(contents) &&
         (identity_probe ||
          contents->GetVisibility() == content::Visibility::VISIBLE);
}

class VibeDevDocumentRequests
    : public content::DocumentUserData<VibeDevDocumentRequests> {
 public:
  base::UnguessableToken latest_open;
  bool preview_in_flight = false;

 private:
  friend class content::DocumentUserData<VibeDevDocumentRequests>;
  explicit VibeDevDocumentRequests(content::RenderFrameHost* frame)
      : DocumentUserData(frame) {}

  DOCUMENT_USER_DATA_KEY_DECL();
};

DOCUMENT_USER_DATA_KEY_IMPL(VibeDevDocumentRequests);

bool IsCurrentPreviewDocument(
    content::WeakDocumentPtr document,
    base::WeakPtr<BrowserWindowInterface> owner,
    scoped_refptr<startup::WorkspaceWindowSession> session,
    const std::string& project,
    const GURL& source_url) {
  auto* frame = document.AsRenderFrameHostIfValid();
  auto* window = frame ? ReadyPackagedWorkspaceWindow(*frame) : nullptr;
  auto* contents = frame ? content::WebContents::FromRenderFrameHost(frame)
                         : nullptr;
  return window && contents && session && window == owner.get() &&
         window->GetWindow() &&
         window->GetWindow()->IsActive() &&
         frame->GetLastCommittedURL() == source_url &&
         window->GetTabStripModel()->GetActiveWebContents() == contents &&
         startup::WorkspaceSessionForWindow(*window) == session &&
         startup::IsVerifiedVibeDevTab(*contents, *session, project);
}

void ReadVerifiedVibeDevPreview(content::RenderFrameHost& frame,
                                const base::DictValue& args,
                                bool for_frame,
                                SettingsReply reply) {
  auto* window = ReadyPackagedWorkspaceWindow(frame);
  auto session = window ? startup::WorkspaceSessionForWindow(*window) : nullptr;
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  const auto* project = args.FindString("project");
  if (args.size() != 1 || !project || !IsVibeDevSelector(*project) || !session ||
      !contents || !startup::IsVerifiedVibeDevTab(*contents, *session, *project) ||
      !window->GetWindow() || !window->GetWindow()->IsActive() ||
      window->GetTabStripModel()->GetActiveWebContents() != contents) {
    std::move(reply).Run(SettingsUiError("Preview is unavailable in this tab"));
    return;
  }
  auto* requests =
      VibeDevDocumentRequests::GetOrCreateForCurrentDocument(&frame);
  if (requests->preview_in_flight || Pending().normal >= kMaxPendingOperations) {
    std::move(reply).Run(SettingsUiError("Preview status check is busy"));
    return;
  }
  requests->preview_in_flight = true;
  const auto source_url = frame.GetLastCommittedURL();
  auto [reply_on_ui, unavailable] = base::SplitOnceCallback(std::move(reply));
  ++Pending().normal;
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(
              [](scoped_refptr<startup::WorkspaceWindowSession> session,
                 std::string project) {
                return ReadVibeDevLocalPreview(*session, project);
              },
              session, *project),
          base::BindOnce(
              [](content::WeakDocumentPtr document,
                 base::WeakPtr<BrowserWindowInterface> original_window,
                 scoped_refptr<startup::WorkspaceWindowSession> session,
                 std::string project, GURL source_url, bool for_frame,
                 SettingsReply reply,
                 std::optional<VerifiedVibeDevPreview> preview) {
                auto* frame = document.AsRenderFrameHostIfValid();
                auto* requests =
                    frame ? VibeDevDocumentRequests::GetForCurrentDocument(frame)
                          : nullptr;
                if (requests) {
                  requests->preview_in_flight = false;
                }
                if (!preview || !IsCurrentPreviewDocument(
                                    document, original_window, session,
                                    project, source_url)) {
                  Finish(false, std::move(reply),
                         SettingsUiError("A live preview is unavailable here"));
                  return;
                }
                GURL target = preview->url;
                if (for_frame) {
                  auto scope_current = base::BindRepeating(
                      &IsCurrentPreviewDocument, document, original_window,
                      session, project, source_url);
                  auto listener_current = base::BindRepeating(
                      [](scoped_refptr<startup::WorkspaceWindowSession> session,
                         const std::string& project,
                         const VerifiedVibeDevPreview& expected) {
                        const auto current =
                            ReadVibeDevLocalPreview(*session, project);
                        return current && *current == expected;
                      },
                      session, project, *preview);
                  target = browser_ui::IssueVibeDevPreviewFrame(
                      *frame, preview->url,
                      base::StrCat({project, "/",
                                    preview->generation.AsLowercaseString(),
                                    "/", base::NumberToString(preview->engine_pid)}),
                      std::move(scope_current), std::move(listener_current));
                }
                if (!target.is_valid()) {
                  Finish(false, std::move(reply),
                         SettingsUiError("A live preview is unavailable here"));
                  return;
                }
                auto result =
                    base::DictValue().Set("ok", true).Set("url", target.spec());
                if (for_frame) {
                  result.Set("openUrl", preview->url.spec());
                }
                Finish(false, std::move(reply), std::move(result));
              },
              frame.GetWeakDocumentPtr(), window->GetWeakPtr(), session,
              *project, source_url, for_frame, std::move(reply_on_ui)))) {
    requests->preview_in_flight = false;
    Finish(false, std::move(unavailable),
           SettingsUiError("Preview status could not be checked"));
  }
}

void VerifyAndOpenVibeDevProject(
    content::RenderFrameHost& frame,
    BrowserWindowInterface& window,
    scoped_refptr<startup::WorkspaceWindowSession> session,
    std::string project,
    std::string task,
    SettingsReply reply) {
  const auto request = base::UnguessableToken::Create();
  VibeDevDocumentRequests::GetOrCreateForCurrentDocument(&frame)->latest_open =
      request;
  auto document = frame.GetWeakDocumentPtr();
  auto window_ref = window.GetWeakPtr();
  const GURL source_url = frame.GetLastCommittedURL();
  ++Pending().normal;
  auto replies = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(
              [](scoped_refptr<startup::WorkspaceWindowSession> session,
                 std::string project, std::string task) {
                return CanOpenVibeDevProject(*session, project, task);
              },
              session, project, task),
          base::BindOnce(
              [](content::WeakDocumentPtr document,
                 base::WeakPtr<BrowserWindowInterface> owner, GURL source_url,
                 scoped_refptr<startup::WorkspaceWindowSession> session,
                 std::string project, std::string task,
                 base::UnguessableToken request, SettingsReply reply,
                 bool verified) {
                auto* frame = document.AsRenderFrameHostIfValid();
                auto* window =
                    frame ? ReadyPackagedWorkspaceWindow(*frame) : nullptr;
                auto* contents =
                    frame ? content::WebContents::FromRenderFrameHost(frame)
                          : nullptr;
                const auto* current_request =
                    frame ? VibeDevDocumentRequests::GetForCurrentDocument(frame)
                          : nullptr;
                if (!verified || !current_request ||
                    current_request->latest_open != request ||
                    !window || window != owner.get() ||
                    !window->GetWindow() || !window->GetWindow()->IsActive() ||
                    frame->GetLastCommittedURL() != source_url ||
                    window->GetTabStripModel()->GetActiveWebContents() !=
                        contents ||
                    startup::WorkspaceSessionForWindow(*window) != session ||
                    !OpenVibeDevProjectTab(*window, *session, project, task)) {
                  Finish(
                      false, std::move(reply),
                      SettingsUiError("Project is unavailable in this workspace"));
                  return;
                }
                Finish(false, std::move(reply),
                       base::DictValue().Set("ok", true));
              },
              document, std::move(window_ref), source_url, session, project,
              task, request, std::move(replies.first)))) {
    Finish(false, std::move(replies.second),
           SettingsUiError("Project status could not be checked. Refresh the "
                           "project details to try again."));
  }
}

BrowserWindowInterface* WorkspaceSyncWindow(content::RenderFrameHost& frame) {
  auto* window = PackagedWorkspaceWindow(frame);
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  if (!window || window->IsDeleteScheduled() || !contents ||
      !base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces) ||
      !IsServerSettingsUrl(frame.GetLastCommittedURL()) ||
      contents->GetController().GetPendingEntry() || !window->IsActive() ||
      window->GetTabStripModel()->GetActiveWebContents() != contents) {
    return nullptr;
  }
  return window;
}

std::optional<std::string> ActiveLocalSyncProfile(Profile& profile,
                                                  const GURL& engine) {
  const auto endpoint = sync::GetLocalSyncEndpoint();
  const auto& prefs = *profile.GetPrefs();
  const auto desired = sync::ReadSyncSettings(prefs);
  const auto active = sync::ActiveSyncSettings(profile);
  if (!endpoint ||
      !url::Origin::Create(endpoint->origin).IsSameOriginWith(engine) ||
      !prefs.GetBoolean(syncer::prefs::kEnableLocalSyncBackend) || !active ||
      !desired || active->route != sync::SyncRoute::kLocal ||
      desired->route != active->route ||
      desired->sync_profile_id != active->sync_profile_id) {
    return std::nullopt;
  }
  return active->sync_profile_id;
}

struct LocalWorkspaceSyncProfile {
  base::DictValue row;
  bool tabs_binding_matches;
};

std::optional<LocalWorkspaceSyncProfile> ParseLocalSyncProfile(
    const std::optional<credential::InboundHttp>& reply,
    std::string_view sign_in_set,
    const std::string& profile_id) {
  if (!reply || reply->status != 200) {
    return std::nullopt;
  }
  const auto result =
      base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  const auto* local = result ? result->FindDict("local") : nullptr;
  const auto* profiles = result ? result->FindList("profiles") : nullptr;
  if (!local || !local->FindBool("enabled").value_or(false) || !profiles) {
    return std::nullopt;
  }
  const auto selected =
      std::ranges::find_if(*profiles, [&](const base::Value& value) {
        const auto* profile = value.GetIfDict();
        const auto* id = profile ? profile->FindString("id") : nullptr;
        const auto* members = profile ? profile->FindList("members") : nullptr;
        return id && *id == profile_id && members &&
               std::ranges::any_of(*members, [](const base::Value& entry) {
                 const auto* member = entry.GetIfDict();
                 const auto* name =
                     member ? member->FindString("member") : nullptr;
                 return name && *name == "local";
               });
      });
  if (selected == profiles->end()) {
    return std::nullopt;
  }
  const auto& row = selected->GetDict();
  return LocalWorkspaceSyncProfile{
      row.Clone(), HasWorkspaceSyncTabsBinding(*result, row, sign_in_set)};
}

std::optional<LocalWorkspaceSyncProfile> ReadLocalSyncProfile(
    scoped_refptr<startup::WorkspaceWindowSession> session,
    std::string sign_in_set,
    const std::string& profile_id) {
  return ParseLocalSyncProfile(
      session->Request("GET", "/api/magician/v2/settings/browser-sync", {}),
      sign_in_set, profile_id);
}

bool VerifyLocalSyncMembership(
    scoped_refptr<startup::WorkspaceWindowSession> session,
    const std::string& profile_id) {
  const auto& workspace = session->workspace();
  return ReadLocalSyncProfile(std::move(session), workspace.sign_in_set,
                              profile_id)
             .has_value();
}

bool SetWorkspaceHistoryMemory(
    scoped_refptr<startup::WorkspaceWindowSession> session,
    const std::string& profile_id,
    base::DictValue binding,
    bool enabled) {
  auto body = base::WriteJson(base::DictValue()
                                  .Set("binding", std::move(binding))
                                  .Set("enabled", enabled));
  if (!body) {
    return false;
  }
  auto reply = session->Request(
      "PUT",
      base::StrCat({"/api/magician/v2/settings/browser-sync/profiles/",
                    profile_id, "/history-memory"}),
      std::move(*body));
  auto result =
      reply && reply->status == 200
          ? base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC)
          : std::nullopt;
  return result && result->FindBool("enabled") == enabled;
}

void FinishWorkspaceHistoryMemory(
    content::WeakDocumentPtr document,
    scoped_refptr<startup::WorkspaceWindowSession> session,
    const base::FilePath& target_profile_path,
    const std::string& profile_id,
    uint64_t endpoint_generation,
    SettingsReply reply,
    bool applied) {
  auto* frame = document.AsRenderFrameHostIfValid();
  auto* window = frame ? WorkspaceSyncWindow(*frame) : nullptr;
  auto* manager =
      g_browser_process ? g_browser_process->profile_manager() : nullptr;
  auto* target = manager ? manager->GetProfileByPath(target_profile_path)
                         : nullptr;
  const bool current =
      window && target &&
      startup::WorkspaceSessionForWindow(*window) == session &&
      sync::GetLocalSyncEndpointGeneration() == endpoint_generation &&
      ActiveLocalSyncProfile(*target, session->roster().engine) == profile_id;
  Finish(false, std::move(reply),
         applied && current
             ? base::DictValue().Set("ok", true)
             : SettingsUiError(
                   "Could not change this sign-in set's History permission."));
}

struct WorkspaceSyncType {
  std::string_view name;
  const char* pref;
  std::string_view field;
};

constexpr WorkspaceSyncType kWorkspaceSyncTypes[] = {
    {"bookmarks", sync::kSyncBookmarksPref, "bookmarks"},
    {"tabs", sync::kSyncTabsPref, "tabs"},
    {"settings", sync::kSyncPreferencesPref, "preferences"},
    {"history", syncer::prefs::kMagicanSyncHistory, "history"},
    {"passwords", syncer::prefs::kMagicanSyncPasswords, "passwords"},
#if BUILDFLAG(ENABLE_EXTENSIONS)
    {"extensions", syncer::prefs::kMagicanSyncExtensions, "extensions"},
#endif
};

bool WorkspaceSyncUnlocked(Profile& profile,
                           const syncer::SyncService* service) {
  const auto* settings = service ? service->GetUserSettings() : nullptr;
  return service && service->IsEngineInitialized() && settings &&
         settings->GetPassphraseType() ==
             syncer::PassphraseType::kCustomPassphrase &&
         !settings->IsPassphraseRequired() &&
         sync::GetSyncStatus(profile).state == sync::SyncStatus::State::kOk;
}

bool CanEnableWorkspacePasswords(bool unlocked,
                                 const syncer::SyncService* service) {
  const auto* settings = service ? service->GetUserSettings() : nullptr;
  return unlocked && settings &&
         settings->GetAllEncryptedDataTypes().Has(syncer::PASSWORDS);
}

void SetWorkspacePasswords(Profile& profile,
                           const syncer::SyncService* service,
                           bool unlocked,
                           bool enabled,
                           SettingsReply reply) {
  if (enabled && !CanEnableWorkspacePasswords(unlocked, service)) {
    std::move(reply).Run(
        SettingsUiError("Unlock encrypted sync before turning on Passwords."));
    return;
  }
  profile.GetPrefs()->SetBoolean(syncer::prefs::kMagicanSyncPasswords, enabled);
  std::move(reply).Run(base::DictValue().Set("ok", true));
}

#if BUILDFLAG(ENABLE_EXTENSIONS)
bool CanEnableWorkspaceExtensions(bool unlocked,
                                  const syncer::SyncService* service) {
  const auto* settings = service ? service->GetUserSettings() : nullptr;
  return unlocked && settings &&
         settings->GetAllEncryptedDataTypes().Has(syncer::EXTENSIONS);
}

void SetWorkspaceExtensions(Profile& profile,
                            const syncer::SyncService* service,
                            bool unlocked,
                            bool enabled,
                            SettingsReply reply) {
  if (enabled && !CanEnableWorkspaceExtensions(unlocked, service)) {
    std::move(reply).Run(SettingsUiError(
        "Unlock encrypted sync before turning on the Extensions list."));
    return;
  }
  profile.GetPrefs()->SetBoolean(syncer::prefs::kMagicanSyncExtensions,
                                 enabled);
  std::move(reply).Run(base::DictValue().Set("ok", true));
}

void RunVerifiedWorkspaceCatalog(content::RenderFrameHost& frame,
                                 BrowserWindowInterface& window,
                                 std::optional<std::string> selected,
                                 SettingsReply reply);
#endif

bool IsVerifiedSyncType(std::string_view type) {
#if BUILDFLAG(ENABLE_EXTENSIONS)
  if (type == "extensions") {
    return true;
  }
#endif
  return type == "tabs" || type == "passwords";
}

std::optional<sync::SyncRotationCheckpoint> ReadWorkspaceResetCheckpoint(
    scoped_refptr<startup::WorkspaceWindowSession> session,
    const std::string& id) {
  const auto profile = ReadLocalSyncProfile(session, id);
  if (!profile || !profile->tabs_binding_matches) {
    return std::nullopt;
  }
  const auto reply = session->Request(
      "GET",
      base::StrCat(
          {"/api/magician/v2/settings/browser-sync/profiles/", id, "/reset"}),
      {});
  if (!reply || reply->status != 200 || reply->body.size() > 1024) {
    return std::nullopt;
  }
  const auto point =
      base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  const auto* birthday = point ? point->FindString("birthday") : nullptr;
  const auto version = point ? point->FindDouble("version") : std::nullopt;
  constexpr double kMaxExactInteger = 9007199254740991.0;
  if (!birthday || birthday->empty() || birthday->size() > 128 || !version ||
      !std::isfinite(*version) || *version < 0 || *version > kMaxExactInteger ||
      std::trunc(*version) != *version) {
    return std::nullopt;
  }
  return sync::SyncRotationCheckpoint{*birthday,
                                      static_cast<int64_t>(*version)};
}

std::optional<std::string> RotateWorkspaceSyncCode(
    scoped_refptr<startup::WorkspaceWindowSession> session,
    scoped_refptr<startup::CustodyLiveness> live,
    bool may_start,
    const std::string& profile_id) {
  if (!live->data.load()) {
    return std::nullopt;
  }
  const auto checkpoint = ReadWorkspaceResetCheckpoint(session, profile_id);
  if (!checkpoint) {
    return std::nullopt;
  }
  const std::string path =
      base::StrCat({"/api/magician/v2/settings/browser-sync/profiles/",
                    profile_id, "/reset/rotation"});
  return sync::RotateStoredSyncKey(
      profile_id, *checkpoint, may_start,
      [&](base::DictValue body) -> std::optional<base::DictValue> {
        if (!live->data.load()) {
          return std::nullopt;
        }
        auto encoded = base::WriteJson(body);
        if (!encoded) {
          return std::nullopt;
        }
        auto reply = session->Request("POST", path, std::move(*encoded));
        if (!reply || reply->status != 200 ||
            reply->body.size() > 1024 * 1024) {
          return std::nullopt;
        }
        return base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
      });
}

void FinishWorkspaceSyncRotation(
    content::WeakDocumentPtr document,
    scoped_refptr<startup::WorkspaceWindowSession> session,
    const std::string& profile_id,
    uint64_t endpoint_generation,
    SettingsReply reply,
    std::optional<std::string> rotation) {
  auto* frame = document.AsRenderFrameHostIfValid();
  auto* window = frame ? WorkspaceSyncWindow(*frame) : nullptr;
  const bool current =
      window && startup::WorkspaceSessionForWindow(*window) == session &&
      sync::GetLocalSyncEndpointGeneration() == endpoint_generation &&
      ActiveLocalSyncProfile(*window->GetProfile(), session->roster().engine) ==
          profile_id;
  if (rotation && current) {
    sync::ReloadSyncKey(*window->GetProfile());
    sync::AcknowledgeStoredSyncRotation(profile_id, *rotation);
  }
  Finish(true, std::move(reply),
         rotation && current
             ? base::DictValue().Set("ok", true)
             : SettingsUiError(
                   "The reset could not be confirmed. Try again here to "
                   "recover the same reset."));
}

void FinishWorkspaceSyncCode(
    content::WeakDocumentPtr document,
    scoped_refptr<startup::WorkspaceWindowSession> session,
    const std::string& profile_id,
    uint64_t endpoint_generation,
    std::string code,
    SettingsReply reply,
    bool authorized) {
  auto* frame = document.AsRenderFrameHostIfValid();
  auto* window = frame ? WorkspaceSyncWindow(*frame) : nullptr;
  if (!authorized || !window ||
      startup::WorkspaceSessionForWindow(*window) != session ||
      sync::GetLocalSyncEndpointGeneration() != endpoint_generation ||
      ActiveLocalSyncProfile(*window->GetProfile(), session->roster().engine) !=
          profile_id ||
      !WorkspaceSyncUnlocked(
          *window->GetProfile(),
          SyncServiceFactory::GetForProfile(window->GetProfile()))) {
    std::ranges::fill(code, '\0');
    Finish(false, std::move(reply),
           SettingsUiError("This sign-in set's sync profile changed."));
    return;
  }
  auto result = base::DictValue().Set("ok", true);
  auto qr = qr_code_generator::GenerateCode(base::as_byte_span(code));
  if (qr.has_value()) {
    // The browser-owned display adds two empty modules of SVG padding.
    // Include two more in the payload to give scanners a four-module margin.
    constexpr int kPadding = 2;
    base::ListValue rows;
    for (int y = -kPadding; y < qr->qr_size + kPadding; ++y) {
      base::ListValue row;
      for (int x = -kPadding; x < qr->qr_size + kPadding; ++x) {
        const bool dark = x >= 0 && x < qr->qr_size && y >= 0 &&
                          y < qr->qr_size &&
                          (qr->data[y * qr->qr_size + x] & 1u) != 0;
        row.Append(dark);
      }
      rows.Append(std::move(row));
    }
    std::ranges::fill(qr->data, 0);
    result.Set("qrModules", std::move(rows));
  }
  result.Set("code", std::move(code));
  Finish(false, std::move(reply), std::move(result));
}

void AuthorizeWorkspaceSyncCode(
    content::WeakDocumentPtr document,
    scoped_refptr<startup::WorkspaceWindowSession> session,
    const std::string& profile_id,
    uint64_t endpoint_generation,
    SettingsReply reply,
    std::optional<std::string> code) {
  if (!code) {
    Finish(false, std::move(reply),
           SettingsUiError(
               "Only the Mac that created the sync code can show it."));
    return;
  }
  auto* frame = document.AsRenderFrameHostIfValid();
  auto* window = frame ? WorkspaceSyncWindow(*frame) : nullptr;
  if (!window || startup::WorkspaceSessionForWindow(*window) != session ||
      sync::GetLocalSyncEndpointGeneration() != endpoint_generation ||
      ActiveLocalSyncProfile(*window->GetProfile(), session->roster().engine) !=
          profile_id) {
    std::ranges::fill(*code, '\0');
    Finish(false, std::move(reply),
           SettingsUiError("This sign-in set's sync profile changed."));
    return;
  }
  // Only authenticated membership metadata goes to the engine. The code
  // stays in the UI callback and is disclosed after the fresh member check.
  auto [task_reply, refused_reply] = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
          base::BindOnce(&VerifyLocalSyncMembership, session, profile_id),
          base::BindOnce(&FinishWorkspaceSyncCode, document, session,
                         profile_id, endpoint_generation, std::move(*code),
                         std::move(task_reply)))) {
    Finish(false, std::move(refused_reply),
           SettingsUiError("Local sync status could not be checked. Refresh "
                           "this sign-in set to try again."));
  }
}

BrowserWindowInterface* PersonalSyncWindow(content::RenderFrameHost& frame) {
  const GURL& url = frame.GetLastCommittedURL();
  if (!IsActiveRegularPrimaryFrame(frame) || !frame.GetWebUI() ||
      !chrome::IsPackagedMagicanUiUrl(url) || !IsServerSettingsUrl(url) ||
      !frame.GetLastCommittedOrigin().IsSameOriginWith(url) ||
      !base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces)) {
    return nullptr;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* collection = GlobalBrowserCollection::GetInstance();
  auto* window =
      collection ? collection->FindBrowserWithTab(contents) : nullptr;
  if (!window || window->IsDeleteScheduled() || !window->IsActive() ||
      window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      startup::RequiresWorkspaceWindowSession(*window) ||
      window->GetTabStripModel()->GetActiveWebContents() != contents ||
      contents->GetController().GetPendingEntry()) {
    return nullptr;
  }
  return window;
}

std::optional<startup::Scope> PersonalSyncScope(Profile& profile) {
  const auto profile_key = reinterpret_cast<uintptr_t>(&profile);
  const auto& startup_session = startup::GetStartupSession();
  auto scope = startup_session.VerifiedScope(profile_key);
  if (!scope || scope->workspace != "default" ||
      !startup_session.RequiresNativeCustody(profile_key) ||
      !g_browser_process || !g_browser_process->local_state() ||
      !g_browser_process->profile_manager()) {
    return std::nullopt;
  }
  auto* manager = g_browser_process->profile_manager();
  const auto& path = profile.GetPath();
  const auto* attributes =
      manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path);
  if (path.DirName() != manager->user_data_dir() || !attributes ||
      attributes->IsSigninRequired() || attributes->IsMagicanSignInSet()) {
    return std::nullopt;
  }
  const auto* local_state = g_browser_process->local_state();
  const auto& mappings = local_state->GetDict(prefs::kMagicanWorkspaceProfiles);
  const auto key = base::StrCat({scope->principal, "/personal"});
  const auto directory = path.BaseName().AsUTF8Unsafe();
  const auto* personal = mappings.Find(key);
  const auto* imported =
      local_state->GetDict(prefs::kMagicanLegacyWorkspaceImports)
          .FindDict(directory);
  if ((imported && imported->contains("mapping_key")) ||
      (personal &&
       (!personal->is_string() || personal->GetString() != directory)) ||
      std::ranges::any_of(mappings, [&](const auto& entry) {
        return entry.first != key && entry.second.is_string() &&
               entry.second.GetString() == directory;
      })) {
    return std::nullopt;
  }
  return scope;
}

std::optional<startup::WorkspaceRoster> VerifyPersonalSyncTabs(
    startup::CustodyOwner owner,
    startup::CustodyTicket ticket,
    startup::Scope expected_scope,
    std::string profile_id) {
  auto roster =
      startup::ReadWorkspaceRoster(std::move(owner), std::move(ticket));
  if (!roster || roster->login_scope != expected_scope) {
    return std::nullopt;
  }
  auto status =
      ParseLocalSyncProfile(startup::ReadPersonalWorkspaceSyncStatus(*roster),
                            roster->rows.front().sign_in_set, profile_id);
  if (!status || !status->tabs_binding_matches) {
    return std::nullopt;
  }
  return roster;
}

void ApplyVerifiedWorkspaceSyncAction(content::RenderFrameHost& frame,
                                      BrowserWindowInterface& window,
                                      std::string_view set,
                                      bool read,
                                      std::string_view type,
                                      std::optional<bool> enabled,
                                      std::optional<std::string> catalog_item,
                                      SettingsReply reply) {
  auto& profile = *window.GetProfile();
  const auto* service = SyncServiceFactory::GetForProfile(&profile);
  const bool unlocked = WorkspaceSyncUnlocked(profile, service);
  const bool tabs_enabled =
      unlocked && profile.GetPrefs()->GetBoolean(sync::kSyncTabsPref);
#if BUILDFLAG(ENABLE_EXTENSIONS)
  if (type == "catalog") {
    RunVerifiedWorkspaceCatalog(frame, window, std::move(catalog_item),
                                 std::move(reply));
    return;
  }
#endif
  if (read) {
    base::ListValue supported;
    supported.Append("tabs").Append("passwords");
    base::ListValue visible_types;
    if (tabs_enabled) {
      visible_types.Append("tabs");
    }
    if (CanEnableWorkspacePasswords(unlocked, service) &&
        profile.GetPrefs()->GetBoolean(syncer::prefs::kMagicanSyncPasswords)) {
      visible_types.Append("passwords");
    }
#if BUILDFLAG(ENABLE_EXTENSIONS)
    supported.Append("extensions");
    if (CanEnableWorkspaceExtensions(unlocked, service) &&
        profile.GetPrefs()->GetBoolean(syncer::prefs::kMagicanSyncExtensions)) {
      visible_types.Append("extensions");
    }
#endif
    std::move(reply).Run(base::DictValue()
                             .Set("ok", true)
                             .Set("set", set)
                             .Set("supported", std::move(supported))
                             .Set("enabled", std::move(visible_types))
                             .Set("locked", !unlocked)
                             .Set("preferencesOnly", true)
                             .Set("historyIntoMemory", false)
                             .Set("historyIntoMemorySupported", false));
    return;
  }
  if (enabled && type == "passwords") {
    SetWorkspacePasswords(profile, service, unlocked, *enabled,
                          std::move(reply));
    return;
  }
#if BUILDFLAG(ENABLE_EXTENSIONS)
  if (enabled && type == "extensions") {
    SetWorkspaceExtensions(profile, service, unlocked, *enabled,
                           std::move(reply));
    return;
  }
#endif
  if (!unlocked || (!enabled && !tabs_enabled)) {
    std::move(reply).Run(SettingsUiError(
        "This sync control is unavailable while sync is locked or off."));
    return;
  }
  if (enabled) {
    HandleSyncSettingsCommand(frame, "syncSetTypes",
                              base::DictValue().Set("tabs", *enabled),
                              std::move(reply));
    return;
  }
  chrome::ShowHistorySubPage(&window, chrome::kChromeUIHistorySyncedTabs);
  std::move(reply).Run(base::DictValue().Set("ok", true));
}

void FinishPersonalSyncTabs(
    content::WeakDocumentPtr document,
    base::WeakPtr<BrowserWindowInterface> original_window,
    std::string profile_id,
    uint64_t endpoint_generation,
    bool read,
    std::string type,
    std::optional<bool> enabled,
    std::optional<std::string> catalog_item,
    SettingsReply reply,
    std::optional<startup::WorkspaceRoster> roster) {
  --Pending().normal;
  auto* frame = document.AsRenderFrameHostIfValid();
  auto* window = frame ? PersonalSyncWindow(*frame) : nullptr;
  if (!roster || !window || window != original_window.get() ||
      !startup::IsWorkspaceRosterEpochCurrent(*roster) ||
      base::Time::Now() >= roster->login_expiry ||
      PersonalSyncScope(*window->GetProfile()) != roster->login_scope ||
      sync::GetLocalSyncEndpointGeneration() != endpoint_generation ||
      ActiveLocalSyncProfile(*window->GetProfile(), roster->engine) !=
          profile_id) {
    std::move(reply).Run(SettingsUiError(
        "This sign-in set's sync profile could not be verified."));
    return;
  }
  ApplyVerifiedWorkspaceSyncAction(*frame, *window, "personal", read, type,
                                   enabled, std::move(catalog_item),
                                   std::move(reply));
}

scoped_refptr<sync::MagicanSyncRoutes> ActivePairedTabsRoutes(
    Profile& profile) {
  const auto& prefs = *profile.GetPrefs();
  const auto desired = sync::ReadSyncSettings(prefs);
  const auto active = sync::ActiveSyncSettings(profile);
  if (!prefs.GetBoolean(syncer::prefs::kEnableLocalSyncBackend) || !active ||
      !desired || active->route != sync::SyncRoute::kPipe ||
      desired->route != active->route ||
      desired->sync_profile_id != active->sync_profile_id) {
    return nullptr;
  }
  return sync::RoutesFor(profile);
}

using PairedWorkspaceIdentity =
    BrowserInitState::MagicanWorkspaceRestoreIdentity;

std::optional<PairedWorkspaceIdentity> PairedWorkspaceForTabs(
    const BrowserWindowInterface& window) {
  const auto* init = BrowserInitState::From(&window);
  if (!init) {
    return std::nullopt;
  }
  if (const auto& binding = init->magican_workspace()) {
    return PairedWorkspaceIdentity{binding->principal, binding->workspace_id,
                                   binding->sign_in_set_id,
                                   binding->generation};
  }
  // This inert reference is only an expected tuple for this command. It
  // never issues a key or grants app requests in the restored window.
  return init->magican_workspace_restore_identity();
}

struct PairedTabsWindow {
  content::WeakDocumentPtr document;
  base::WeakPtr<BrowserWindowInterface> window;
  std::optional<PairedWorkspaceIdentity> workspace;
  edge::EdgeSyncPipeAccess access;
  uint64_t engine_revision;
  uint64_t sync_revision;

  content::RenderFrameHost* CurrentFrame(
      sync::MagicanSyncRoutes& routes) const {
    auto* frame = document.AsRenderFrameHostIfValid();
    if (!frame || !window ||
        settings::EngineRouteRevision() != engine_revision ||
        ActivePairedTabsRoutes(*window->GetProfile()).get() != &routes) {
      return nullptr;
    }
    if (workspace) {
      if (WorkspaceSyncWindow(*frame) != window.get() ||
          PairedWorkspaceForTabs(*window) != workspace) {
        return nullptr;
      }
    } else if (PersonalSyncWindow(*frame) != window.get() ||
               window->GetProfile()->GetPath() != access.owner_profile_path) {
      return nullptr;
    }
    const auto current = edge::GetSyncPipeAccess();
    if (!current || current->lease != access.lease ||
        current->bearer != access.bearer ||
        current->device_id != access.device_id ||
        current->owner_profile_path != access.owner_profile_path ||
        current->engine_origin != access.engine_origin) {
      return nullptr;
    }
    routes.Refresh();
    return routes.route_revision() == sync_revision
               ? document.AsRenderFrameHostIfValid()
               : nullptr;
  }

  std::optional<std::string> VerifyOffer(const base::DictValue& offer,
                                         std::string_view profile_id) const {
    auto* manager =
        g_browser_process ? g_browser_process->profile_manager() : nullptr;
    auto* owner = manager ? manager->GetProfileByPath(access.owner_profile_path)
                          : nullptr;
    if (!owner || !window) {
      return std::nullopt;
    }
    const auto target =
        welcome::ResolvePairedBookmarkTarget(*owner, offer, access);
    if (!target || target->sync_id != profile_id ||
        window->GetProfile()->GetPath() !=
            manager->user_data_dir().Append(
                base::FilePath::FromUTF8Unsafe(target->directory))) {
      return std::nullopt;
    }
    if (workspace) {
      if (HasPairedWorkspaceTabsBinding(
              offer, workspace->principal, workspace->sign_in_set_id,
              profile_id)) {
        return workspace->sign_in_set_id;
      }
      return std::nullopt;
    }
    // The untagged owner uses only the remote default Personal workspace.
    // This tuple comes from the live paired offer, not a local roster.
    const auto* principal = offer.FindString("principal");
    if (target->personal && principal &&
        HasPairedWorkspaceTabsBinding(offer, *principal, "personal",
                                      profile_id)) {
      return std::string("personal");
    }
    return std::nullopt;
  }
};

bool IsPairedProductLanding(const GURL& url) {
  return url.path() == "/paired-product" && !url.has_query() && !url.has_ref();
}

BrowserWindowInterface* PairedProductReadWindow(
    content::RenderFrameHost& frame) {
  if (const auto* document =
          HostedWorkspaceDocument::GetForCurrentDocument(&frame)) {
    return CanReadHostedProduct(frame, *document) ? document->owner.get()
                                                  : nullptr;
  }
  return IsPairedProductLanding(frame.GetLastCommittedURL())
             ? ReadyPackagedWorkspaceWindow(frame)
             : nullptr;
}

class PairedProductWindow;
using PairedProductWindows =
    std::map<base::UnguessableToken, std::unique_ptr<PairedProductWindow>>;
PairedProductWindows& ProductWindows();

class PairedProductWindow {
 public:
  PairedProductWindow(BrowserWindowInterface& owner,
                      base::UnguessableToken key,
                      PairedProductBinding binding,
                      edge::EdgeSyncPipeAccess access,
                      scoped_refptr<sync::MagicanSyncRoutes> routes,
                      bool chat_write)
      : owner_(owner.GetWeakPtr()),
        binding_(std::move(binding)),
        access_(std::move(access)),
        routes_(std::move(routes)),
        sync_revision_(routes_->route_revision()),
        chat_write_(chat_write),
        close_(owner.RegisterBrowserDidClose(base::BindRepeating(
            [](base::UnguessableToken key, BrowserWindowInterface*) {
              ProductWindows().erase(key);
            },
            key))) {}

  ~PairedProductWindow() { live_->data.store(false); }

  static PairedProductWindow* For(BrowserWindowInterface& window) {
    const auto* init = BrowserInitState::From(&window);
    if (!init || init->magican_paired_product_key().is_empty()) {
      return nullptr;
    }
    const auto found =
        ProductWindows().find(init->magican_paired_product_key());
    return found != ProductWindows().end() &&
                   found->second->owner_.get() == &window
               ? found->second.get()
               : nullptr;
  }

  bool Current() const {
    if (!owner_ || owner_->IsDeleteScheduled() ||
        !base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces) ||
        settings::EngineRouteRevision() != binding_.engine_route_revision ||
        ActivePairedTabsRoutes(*owner_->GetProfile()) != routes_) {
      return false;
    }
    const auto access = edge::GetSyncPipeAccess();
    if (!access || !SamePairedProductPipe(access_, *access)) {
      return false;
    }
    routes_->Refresh();
    return routes_->route_revision() == sync_revision_;
  }

  void Invalidate() {
    live_->data.store(false);
    record_.grant.reset();
    record_.state = PairedProductState::kUnavailable;
  }

  std::optional<PairedChatPin> PinChat() const {
    if (!chat_write_ || !Current() || !CanRead() ||
        !record_.grant->Allows("chat_enqueue") ||
        !record_.grant->Allows("chat_attachment_write")) {
      return std::nullopt;
    }
    return PairedChatPin{access_,       binding_, window_, record_.request_id,
                         record_.grant, live_};
  }

  base::DictValue Projection() const {
    const bool ready = CanRead() && record_.grant->HasRoutes();
    auto result = base::DictValue()
                      .Set("ok", true)
                      .Set("state", PairedProductStateName(record_.state))
                      .Set("ready", ready);
    if (ready) {
      result.Set("routes", record_.grant->ProjectRoutes());
    }
    if (chat_write_) {
      result.Set("requestedChatWrite", true);
      result.Set("chatWriteReady",
                 ready && record_.grant->Allows("chat_enqueue") &&
                     record_.grant->Allows("chat_attachment_write"));
    }
    if (record_.request_id.is_valid()) {
      result.Set("comparisonCode",
                 base::ToUpperASCII(
                     record_.request_id.AsLowercaseString().substr(0, 8)));
    }
    return result;
  }

  void Read(content::RenderFrameHost& frame,
            std::string_view command,
            const base::DictValue& args,
            SettingsReply reply) {
    const bool events = command == "workspacePairedProductEvents";
    const auto* operation = events ? nullptr : args.FindString("operation");
    const auto* input = args.FindDict(events ? "selector" : "input");
    const auto* after = events ? args.FindString("after") : nullptr;
    const std::string route = events      ? "events_page"
                              : operation ? *operation
                                          : std::string();
    if (!Current()) {
      Invalidate();
    }
    auto* contents = content::WebContents::FromRenderFrameHost(&frame);
    if (!contents || PairedProductReadWindow(frame) != owner_.get() ||
        contents->GetVisibility() != content::Visibility::VISIBLE ||
        magican::NoAiTab(contents) || !CanRead() ||
        !record_.grant->Allows(route) || !input ||
        args.size() != (events && !after ? 1u : 2u) || data_in_flight_ ||
        Pending().normal >= kMaxPendingOperations) {
      std::move(reply).Run(SettingsUiError("Paired Workspace is unavailable."));
      return;
    }

    auto* hosted = HostedWorkspaceDocument::GetForCurrentDocument(&frame);
    auto document_live = hosted ? hosted->RequestLifetime() : nullptr;
    auto read = base::BindOnce(
        [](edge::EdgeSyncPipeAccess access, PairedProductBinding binding,
           base::Uuid window, base::Uuid request_id,
           scoped_refptr<PairedProductGrant> grant,
           scoped_refptr<startup::CustodyLiveness> live,
           scoped_refptr<startup::CustodyLiveness> document_live, bool events,
           std::string route, base::DictValue input,
           std::optional<std::string> cursor)
            -> std::optional<base::DictValue> {
          return events
                     ? ReadPairedProductEvents(
                           access, binding, window, request_id, *grant, *live,
                           std::move(input), std::move(cursor),
                           document_live.get())
                     : ReadPairedProduct(access, binding, window, request_id,
                                         *grant, *live, route, std::move(input),
                                         document_live.get());
        },
        access_, binding_, window_, record_.request_id, record_.grant, live_,
        document_live, events, route, input->Clone(),
        after ? std::make_optional(*after) : std::nullopt);
    data_in_flight_ = true;
    ++Pending().normal;
    auto [done, refused] = base::SplitOnceCallback(std::move(reply));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
            std::move(read),
            base::BindOnce(
                [](base::WeakPtr<PairedProductWindow> self,
                   content::WeakDocumentPtr document,
                   scoped_refptr<PairedProductGrant> sent, std::string route,
                   scoped_refptr<startup::CustodyLiveness> document_live,
                   SettingsReply reply, std::optional<base::DictValue> result) {
                  if (self) {
                    self->data_in_flight_ = false;
                  }
                  auto* frame = document.AsRenderFrameHostIfValid();
                  auto* contents =
                      frame ? content::WebContents::FromRenderFrameHost(frame)
                            : nullptr;
                  if (!self || !frame || !result || !contents ||
                      (document_live && !document_live->data.load()) ||
                      contents->GetVisibility() !=
                          content::Visibility::VISIBLE ||
                      magican::NoAiTab(contents) || !self->Current() ||
                      !self->CanRead() ||
                      self->record_.grant->secret() != sent->secret() ||
                      self->record_.grant->pairing_revision() !=
                          sent->pairing_revision() ||
                      !self->record_.grant->Allows(route) ||
                      PairedProductReadWindow(*frame) != self->owner_.get()) {
                    Finish(false, std::move(reply),
                           SettingsUiError("Paired Workspace is unavailable."));
                    return;
                  }
                  result->Set("ok", true);
                  Finish(false, std::move(reply), std::move(*result));
                },
                weak_factory_.GetWeakPtr(), frame.GetWeakDocumentPtr(),
                record_.grant, route, document_live, std::move(done)))) {
      data_in_flight_ = false;
      Finish(false, std::move(refused),
             SettingsUiError("Paired Workspace is unavailable."));
    }
  }

  void CreateChat(content::RenderFrameHost& frame, SettingsReply reply) {
    auto* contents = content::WebContents::FromRenderFrameHost(&frame);
    if (!Current() || !CanRead() || !record_.grant->Allows("chat_create") ||
        !contents ||
        contents->GetVisibility() != content::Visibility::VISIBLE ||
        magican::NoAiTab(contents) || data_in_flight_ ||
        Pending().normal >= kMaxPendingOperations ||
        (pending_create_.is_valid() && create_request_ != record_.request_id) ||
        !frame.ConsumeTransientUserActivation()) {
      std::move(reply).Run(SettingsUiError("Paired Workspace is unavailable."));
      return;
    }
    if (!pending_create_.is_valid()) {
      pending_create_ = base::Uuid::GenerateRandomV4();
      create_request_ = record_.request_id;
    }
    // Keep the key on an uncertain response. The serving owner can return
    // the same durable receipt when the person retries.
    data_in_flight_ = true;
    ++Pending().normal;
    auto [done, refused] = base::SplitOnceCallback(std::move(reply));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
            base::BindOnce(
                [](edge::EdgeSyncPipeAccess access,
                   PairedProductBinding binding, base::Uuid window,
                   base::Uuid request, scoped_refptr<PairedProductGrant> grant,
                   scoped_refptr<startup::CustodyLiveness> live,
                   base::Uuid operation) {
                  return CreatePairedConversation(access, binding, window,
                                                  request, *grant, *live,
                                                  operation);
                },
                access_, binding_, window_, create_request_, record_.grant,
                live_, pending_create_),
            base::BindOnce(
                [](base::WeakPtr<PairedProductWindow> self,
                   content::WeakDocumentPtr document,
                   scoped_refptr<PairedProductGrant> sent, SettingsReply reply,
                   std::optional<base::DictValue> result) {
                  if (self) {
                    self->data_in_flight_ = false;
                  }
                  auto* frame = document.AsRenderFrameHostIfValid();
                  auto* contents =
                      frame ? content::WebContents::FromRenderFrameHost(frame)
                            : nullptr;
                  if (!self || !frame || !contents || !result ||
                      contents->GetVisibility() !=
                          content::Visibility::VISIBLE ||
                      magican::NoAiTab(contents) || !self->Current() ||
                      !self->CanRead() ||
                      self->record_.request_id != self->create_request_ ||
                      self->record_.grant->secret() != sent->secret() ||
                      self->record_.grant->pairing_revision() !=
                          sent->pairing_revision() ||
                      !self->record_.grant->Allows("chat_create") ||
                      ReadyPackagedWorkspaceWindow(*frame) !=
                          self->owner_.get() ||
                      !IsPairedProductLanding(frame->GetLastCommittedURL())) {
                    Finish(false, std::move(reply),
                           SettingsUiError("Paired Workspace is unavailable."));
                    return;
                  }
                  self->pending_create_ = base::Uuid();
                  self->create_request_ = base::Uuid();
                  result->Set("ok", true);
                  Finish(false, std::move(reply), std::move(*result));
                },
                weak_factory_.GetWeakPtr(), frame.GetWeakDocumentPtr(),
                record_.grant, std::move(done)))) {
      data_in_flight_ = false;
      Finish(false, std::move(refused),
             SettingsUiError("Paired Workspace is unavailable."));
    }
  }

  void Check(content::RenderFrameHost& frame, SettingsReply reply) {
    if (!Current()) {
      Invalidate();
      std::move(reply).Run(Projection());
      return;
    }
    if (in_flight_ || base::TimeTicks::Now() < next_check_) {
      std::move(reply).Run(Projection());
      return;
    }
    if (record_.state == PairedProductState::kDenied ||
        record_.state == PairedProductState::kRevoked ||
        record_.state == PairedProductState::kExpired || !live_->data.load()) {
      std::move(reply).Run(Projection());
      return;
    }
    if (Pending().normal >= kMaxPendingOperations) {
      std::move(reply).Run(Projection());
      return;
    }
    in_flight_ = true;
    next_check_ = base::TimeTicks::Now() + base::Seconds(3);
    ++Pending().normal;
    auto [done, refused] = base::SplitOnceCallback(std::move(reply));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
            base::BindOnce(
                [](edge::EdgeSyncPipeAccess access,
                   PairedProductBinding binding, base::Uuid window,
                   PairedProductExchange previous,
                   scoped_refptr<startup::CustodyLiveness> live,
                   bool chat_write) {
                  if (!previous.request_id.is_valid()) {
                    return PreparePairedProductSession(access, binding, window,
                                                       *live, chat_write);
                  }
                  return CheckPairedProductSession(
                      access, binding, window, previous.request_id,
                      std::move(previous.grant), previous.deadline, *live);
                },
                access_, binding_, window_, record_, live_, chat_write_),
            base::BindOnce(
                [](base::WeakPtr<PairedProductWindow> self,
                   content::WeakDocumentPtr document, SettingsReply reply,
                   PairedProductExchange next) {
                  if (self) {
                    self->in_flight_ = false;
                  }
                  auto* frame = document.AsRenderFrameHostIfValid();
                  const bool current = self && self->Current();
                  if (!current || !frame ||
                      ReadyPackagedWorkspaceWindow(*frame) !=
                          self->owner_.get() ||
                      !IsPairedProductLanding(frame->GetLastCommittedURL())) {
                    if (self && !current) {
                      self->Invalidate();
                    }
                    Finish(false, std::move(reply),
                           SettingsUiError("Paired Workspace is unavailable."));
                    return;
                  }
                  // A lost reply keeps the exact request available for a
                  // later status check, without authorizing product traffic.
                  if (next.request_id.is_valid()) {
                    self->record_ = std::move(next);
                  } else {
                    self->record_.state = next.state;
                  }
                  const auto state = self->record_.state;
                  if (state == PairedProductState::kDenied ||
                      state == PairedProductState::kRevoked ||
                      state == PairedProductState::kExpired) {
                    self->live_->data.store(false);
                    self->record_.grant.reset();
                  }
                  Finish(false, std::move(reply), self->Projection());
                },
                weak_factory_.GetWeakPtr(), frame.GetWeakDocumentPtr(),
                std::move(done)))) {
      in_flight_ = false;
      Finish(false, std::move(refused), Projection());
    }
  }

 private:
  bool CanRead() const {
    return live_->data.load() &&
           record_.state == PairedProductState::kApproved && record_.grant &&
           record_.grant->deadline() > base::TimeTicks::Now();
  }

  const base::WeakPtr<BrowserWindowInterface> owner_;
  const PairedProductBinding binding_;
  const edge::EdgeSyncPipeAccess access_;
  const scoped_refptr<sync::MagicanSyncRoutes> routes_;
  const uint64_t sync_revision_;
  const bool chat_write_;
  const base::Uuid window_ = base::Uuid::GenerateRandomV4();
  const scoped_refptr<startup::CustodyLiveness> live_ =
      base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);
  const base::CallbackListSubscription close_;
  PairedProductExchange record_;
  base::TimeTicks next_check_;
  bool in_flight_ = false;
  base::Uuid pending_create_;
  base::Uuid create_request_;
  bool data_in_flight_ = false;
  base::WeakPtrFactory<PairedProductWindow> weak_factory_{this};
};

PairedProductWindows& ProductWindows() {
  static base::NoDestructor<PairedProductWindows> windows;
  return *windows;
}

void FinishOpenPairedProduct(PairedTabsWindow source,
                             scoped_refptr<sync::MagicanSyncRoutes> routes,
                             bool chat_write,
                             SettingsReply reply,
                             std::optional<base::DictValue> offer) {
  auto* frame = source.CurrentFrame(*routes);
  const auto& sync_profile = routes->settings().sync_profile_id;
  const auto set =
      frame && offer ? source.VerifyOffer(*offer, sync_profile) : std::nullopt;
  if (!set) {
    Finish(false, std::move(reply),
           SettingsUiError("Confirm this Mac’s paired sign-in set first."));
    return;
  }
  const auto* binding = offer->FindDict("binding");
  const auto* generation =
      binding ? binding->FindString("workspace_generation") : nullptr;
  const auto* principal = offer->FindString("principal");
  const auto* workspace = offer->FindString("workspace_id");
  if (!generation || !principal || !workspace) {
    Finish(false, std::move(reply),
           SettingsUiError("Paired Workspace is unavailable."));
    return;
  }
  auto& profile = *source.window->GetProfile();
  if (GetBrowserWindowCreationStatusForProfile(profile) !=
      BrowserWindowInterface::CreationStatus::kOk) {
    Finish(false, std::move(reply),
           SettingsUiError("Paired Workspace is unavailable."));
    return;
  }
  BrowserWindowCreateParams params(profile, /*from_user_gesture=*/true);
  params.should_trigger_session_restore = false;
  params.omit_from_session_restore = true;
  const auto key = base::UnguessableToken::Create();
  params.magican_paired_product_key = key;
  PairedProductBinding pinned{*principal,   *workspace,
                              *set,         *generation,
                              sync_profile, source.engine_revision};
  CreateBrowserWindow(
      std::move(params),
      base::BindOnce(
          [](PairedTabsWindow source,
             scoped_refptr<sync::MagicanSyncRoutes> routes,
             PairedProductBinding binding, base::UnguessableToken key,
             bool chat_write, SettingsReply reply,
             BrowserWindowInterface* window) {
            const auto* init =
                window ? BrowserInitState::From(window) : nullptr;
            if (!window || !window->GetWindow() || !init ||
                init->magican_paired_product_key() != key ||
                !source.CurrentFrame(*routes)) {
              if (window && window->GetWindow()) {
                window->GetWindow()->Close();
              }
              Finish(false, std::move(reply),
                     SettingsUiError("Paired Workspace is unavailable."));
              return;
            }
            auto paired = std::make_unique<PairedProductWindow>(
                *window, key, std::move(binding), std::move(source.access),
                std::move(routes), chat_write);
            if (!paired->Current()) {
              window->GetWindow()->Close();
              Finish(false, std::move(reply),
                     SettingsUiError("Paired Workspace is unavailable."));
              return;
            }
            ProductWindows().emplace(key, std::move(paired));
            const GURL landing = GURL(chrome::kPackagedMagicanUiOrigin)
                                     .Resolve("/paired-product");
            if (!chrome::AddSelectedTabWithURL(
                    window, landing, ui::PAGE_TRANSITION_AUTO_BOOKMARK)) {
              window->GetWindow()->Close();
              Finish(false, std::move(reply),
                     SettingsUiError("Paired Workspace is unavailable."));
              return;
            }
            window->GetWindow()->Show();
            Finish(false, std::move(reply), base::DictValue().Set("ok", true));
          },
          std::move(source), std::move(routes), std::move(pinned), key,
          chat_write, std::move(reply)));
}

class PendingPairedTabs : public base::RefCounted<PendingPairedTabs> {
 public:
  std::unique_ptr<sync::HubRequest> request;

 private:
  friend class base::RefCounted<PendingPairedTabs>;
  ~PendingPairedTabs() = default;
};

constexpr char kPairedTabsUnverified[] =
    "This sign-in set's paired sync profile could not be verified.";

void ReadPairedTabs(PairedTabsWindow binding,
                    scoped_refptr<sync::MagicanSyncRoutes> routes,
                    bool current_set,
                    bool read,
                    std::optional<std::string> requested_set,
                    std::string type,
                    std::optional<bool> enabled,
                    std::optional<std::string> catalog_item,
                    SettingsReply reply,
                    std::optional<edge::SelectedEngineRoute> engine) {
  if (!engine || engine->revision != binding.engine_revision ||
      engine->url != binding.access.engine_origin ||
      !binding.CurrentFrame(*routes)) {
    Finish(false, std::move(reply), SettingsUiError(kPairedTabsUnverified));
    return;
  }
  auto pending = base::MakeRefCounted<PendingPairedTabs>();
  const uint64_t revision = binding.sync_revision;
  pending->request = sync::StartHubRequest(
      routes, "GET", "/api/magician/v2/browser-sync/join-offer", {},
      base::Seconds(5),
      base::BindOnce(
          [](scoped_refptr<PendingPairedTabs> pending, PairedTabsWindow binding,
             scoped_refptr<sync::MagicanSyncRoutes> routes, bool current_set,
             bool read, std::optional<std::string> requested_set,
             std::string type, std::optional<bool> enabled,
             std::optional<std::string> catalog_item, SettingsReply reply,
             sync::HubResponse result) {
            pending->request.reset();
            auto* frame = binding.CurrentFrame(*routes);
            const auto set =
                frame && !result.rejected && result.http_status == 200 &&
                        result.json
                    ? binding.VerifyOffer(*result.json,
                                          routes->settings().sync_profile_id)
                    : std::nullopt;
            if (!set || (requested_set && *requested_set != *set)) {
              Finish(false, std::move(reply),
                     SettingsUiError(kPairedTabsUnverified));
              return;
            }
            if (current_set) {
              const std::string* principal =
                  result.json->FindString("principal");
              auto response = base::DictValue().Set("ok", true).Set("set", *set);
              // VerifyOffer checked the exact paired device, browser profile
              // and scoped sign-in set. Only that proof can label this Mac.
              if (principal && !principal->empty()) {
                response.Set(
                    "currentDevice",
                    base::DictValue()
                        .Set("deviceId", binding.access.device_id)
                        .Set("principal", *principal)
                        .Set("workspace",
                             binding.workspace ? binding.workspace->workspace_id
                                               : std::string("default")));
              }
              Finish(false, std::move(reply), std::move(response));
              return;
            }
            --Pending().normal;
            ApplyVerifiedWorkspaceSyncAction(*frame, *binding.window, *set, read,
                                             type, enabled, std::move(catalog_item),
                                             std::move(reply));
          },
          pending, std::move(binding), routes, current_set, read,
          std::move(requested_set), std::move(type), enabled,
          std::move(catalog_item), std::move(reply)),
      /*update_route_status=*/false, revision);
}

void RunPairedTabsCommand(content::RenderFrameHost& frame,
                          BrowserWindowInterface& window,
                          bool tagged,
                          scoped_refptr<sync::MagicanSyncRoutes> routes,
                          std::string_view command,
                          const base::DictValue& args,
                          SettingsReply reply) {
  const bool current_set = command == "workspaceSyncCurrentSet";
  const bool catalog_open = command == "workspaceSyncOpenStoreItem";
  const bool catalog = catalog_open || command == "workspaceSyncExtensions";
  const auto* catalog_item = catalog_open ? args.FindString("id") : nullptr;
  const bool read = command == "workspaceSyncStatus";
  const bool write = command == "workspaceSyncSetType";
  const bool open = command == "workspaceSyncOpenTabs";
  const auto* type = args.FindString("type");
  const auto* set = args.FindString("set");
  const auto enabled = write ? args.FindBool("on") : std::nullopt;
  const std::string action = catalog ? "catalog" : type ? *type : std::string();
  auto access = edge::GetSyncPipeAccess();
  auto workspace = tagged ? PairedWorkspaceForTabs(window) : std::nullopt;
  if (!access || access->owner_profile_path.empty() || (tagged && !workspace) ||
      (!tagged &&
       window.GetProfile()->GetPath() != access->owner_profile_path) ||
      (!current_set && !read && !write && !open && !catalog) ||
      args.size() != (current_set     ? 0u
                      : write        ? 3u
                      : catalog_open ? 2u
                                     : 1u) ||
      (!current_set && (!set || set->empty())) ||
      (write && (!type || !IsVerifiedSyncType(*type) || !enabled)) ||
      Pending().normal >= kMaxPendingOperations ||
      ((write || open || catalog_open) && !frame.ConsumeTransientUserActivation())) {
    std::move(reply).Run(SettingsUiError(kPairedTabsUnverified));
    return;
  }
  routes->Refresh();
  PairedTabsWindow binding{frame.GetWeakDocumentPtr(),
                           window.GetWeakPtr(),
                           std::move(workspace),
                           std::move(*access),
                           settings::EngineRouteRevision(),
                           routes->route_revision()};
  auto [task_reply, refused_reply] = base::SplitOnceCallback(std::move(reply));
  ++Pending().normal;
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
          base::BindOnce(&edge::ReadSelectedSettingsEngineRoute),
          base::BindOnce(&ReadPairedTabs, std::move(binding), std::move(routes),
                         current_set, read,
                         set ? std::make_optional(*set) : std::nullopt,
                         action, enabled,
                         catalog_item ? std::make_optional(*catalog_item)
                                      : std::nullopt,
                         std::move(task_reply)))) {
    Finish(false, std::move(refused_reply),
           SettingsUiError(kPairedTabsUnverified));
  }
}

base::DictValue LocalEngineMac(const startup::Scope& scope) {
  return base::DictValue()
      .Set("runsEngine", true)
      .Set("deviceId", "local")
      .Set("principal", scope.principal)
      .Set("workspace", scope.workspace);
}

void ReadPersonalSyncCurrentSet(content::RenderFrameHost& frame,
                                BrowserWindowInterface& window,
                                const startup::Scope& scope,
                                SettingsReply reply) {
  if (!sync::GetLocalSyncEndpoint()) {
    std::move(reply).Run(
        base::DictValue().Set("ok", true).Set("set", "personal"));
    return;
  }
  if (Pending().normal >= kMaxPendingOperations) {
    std::move(reply).Run(SettingsUiError(kPairedTabsUnverified));
    return;
  }
  auto owner = startup::MakeCustodyOwner(window.GetProfile()->GetPath());
  auto ticket = startup::ObserveCustody(owner);
  auto [task_reply, refused_reply] = base::SplitOnceCallback(std::move(reply));
  ++Pending().normal;
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
          base::BindOnce(&startup::ReadWorkspaceRoster, std::move(owner),
                         std::move(ticket)),
          base::BindOnce(
              [](content::WeakDocumentPtr document,
                 base::WeakPtr<BrowserWindowInterface> original_window,
                 startup::Scope expected, uint64_t endpoint_generation,
                 SettingsReply reply,
                 std::optional<startup::WorkspaceRoster> roster) {
                auto* frame = document.AsRenderFrameHostIfValid();
                auto* window = frame ? PersonalSyncWindow(*frame) : nullptr;
                const auto endpoint = sync::GetLocalSyncEndpoint();
                if (!window || window != original_window.get() || !roster ||
                    !startup::IsWorkspaceRosterCurrent(*roster) ||
                    base::Time::Now() >= roster->login_expiry ||
                    PersonalSyncScope(*window->GetProfile()) != expected ||
                    roster->login_scope != expected || !endpoint ||
                    sync::GetLocalSyncEndpointGeneration() !=
                        endpoint_generation) {
                  Finish(false, std::move(reply),
                         SettingsUiError(kPairedTabsUnverified));
                  return;
                }
                auto result =
                    base::DictValue().Set("ok", true).Set("set", "personal");
                if (url::Origin::Create(endpoint->origin)
                        .IsSameOriginWith(roster->engine)) {
                  result.Set("currentDevice", LocalEngineMac(expected));
                }
                Finish(false, std::move(reply), std::move(result));
              },
              frame.GetWeakDocumentPtr(), window.GetWeakPtr(), scope,
              sync::GetLocalSyncEndpointGeneration(), std::move(task_reply)))) {
    Finish(false, std::move(refused_reply),
           SettingsUiError(kPairedTabsUnverified));
  }
}

void RunPersonalSyncTabsCommand(content::RenderFrameHost& frame,
                                std::string_view command,
                                const base::DictValue& args,
                                SettingsReply reply) {
  auto* window = PersonalSyncWindow(frame);
  if (window) {
    if (auto routes = ActivePairedTabsRoutes(*window->GetProfile())) {
      RunPairedTabsCommand(frame, *window, /*tagged=*/false, std::move(routes),
                           command, args, std::move(reply));
      return;
    }
  }
  auto scope = window ? PersonalSyncScope(*window->GetProfile()) : std::nullopt;
  if (scope && command == "workspaceSyncCurrentSet" && args.empty()) {
    ReadPersonalSyncCurrentSet(frame, *window, *scope, std::move(reply));
    return;
  }
  const bool catalog_open = command == "workspaceSyncOpenStoreItem";
  const bool catalog = catalog_open || command == "workspaceSyncExtensions";
  const auto* catalog_item = catalog_open ? args.FindString("id") : nullptr;
  const bool read = command == "workspaceSyncStatus";
  const bool write = command == "workspaceSyncSetType";
  const auto* set = args.FindString("set");
  const auto* type = args.FindString("type");
  const auto enabled = write ? args.FindBool("on") : std::nullopt;
  const std::string action = catalog ? "catalog" : type ? *type : std::string();
  if (!scope || !set || *set != "personal" ||
      (!read && !write && !catalog && command != "workspaceSyncOpenTabs") ||
      args.size() != (write ? 3u : catalog_open ? 2u : 1u) ||
      (write && (!type || !IsVerifiedSyncType(*type) || !enabled)) ||
      Pending().normal >= kMaxPendingOperations) {
    std::move(reply).Run(
        SettingsUiError("This sync control is unavailable in this workspace."));
    return;
  }
  const auto endpoint = sync::GetLocalSyncEndpoint();
  const auto active_profile =
      endpoint ? ActiveLocalSyncProfile(*window->GetProfile(), endpoint->origin)
               : std::nullopt;
  if (!active_profile || ((write || catalog_open || (!read && !catalog)) &&
                          !frame.ConsumeTransientUserActivation())) {
    std::move(reply).Run(SettingsUiError(
        "This Mac has no active local sync for this sign-in set."));
    return;
  }
  auto owner = startup::MakeCustodyOwner(window->GetProfile()->GetPath());
  auto ticket = startup::ObserveCustody(owner);
  auto [task_reply, refused_reply] = base::SplitOnceCallback(std::move(reply));
  ++Pending().normal;
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
          base::BindOnce(&VerifyPersonalSyncTabs, std::move(owner),
                         std::move(ticket), std::move(*scope), *active_profile),
          base::BindOnce(&FinishPersonalSyncTabs, frame.GetWeakDocumentPtr(),
                         window->GetWeakPtr(), *active_profile,
                         sync::GetLocalSyncEndpointGeneration(), read,
                         action, enabled,
                         catalog_item ? std::make_optional(*catalog_item)
                                      : std::nullopt,
                         std::move(task_reply)))) {
    Finish(false, std::move(refused_reply),
           SettingsUiError("Local sync status could not be checked."));
  }
}

#if BUILDFLAG(ENABLE_EXTENSIONS)
void FinishWorkspaceCatalogCommand(
    content::WeakDocumentPtr document,
    scoped_refptr<startup::WorkspaceWindowSession> session,
    const std::string& profile_id,
    uint64_t endpoint_generation,
    std::optional<std::string> selected,
    SettingsReply reply,
    std::optional<LocalWorkspaceSyncProfile> verified) {
  auto* frame = document.AsRenderFrameHostIfValid();
  auto* window = frame ? WorkspaceSyncWindow(*frame) : nullptr;
  if (!window || !verified || !verified->tabs_binding_matches ||
      startup::WorkspaceSessionForWindow(*window) != session ||
      sync::GetLocalSyncEndpointGeneration() != endpoint_generation ||
      ActiveLocalSyncProfile(*window->GetProfile(), session->roster().engine) !=
          profile_id) {
    Finish(
        false, std::move(reply),
        SettingsUiError("This sign-in set's extension list is unavailable."));
    return;
  }

  --Pending().normal;
  RunVerifiedWorkspaceCatalog(*frame, *window, std::move(selected), std::move(reply));
}

constexpr net::NetworkTrafficAnnotationTag kCatalogStoreAvailability =
    net::DefineNetworkTrafficAnnotation("magican_extension_store_availability", R"(
      semantics {
        sender: "Magican Devices and sync"
        description: "Checks whether a synced extension is still listed in the Chrome Web Store."
        trigger: "The user clicks Open in store for one extension in the encrypted synced list."
        data: "The selected public Chrome Web Store extension ID."
        destination: GOOGLE_OWNED_SERVICE
      }
      policy {
        cookies_allowed: NO
        setting: "Extensions sync is off by default. This request requires an explicit click."
        policy_exception_justification: "Not implemented."
      })");

void CheckExtensionStoreListing(content::RenderFrameHost& frame,
                                BrowserWindowInterface& window,
                                const std::string& selected,
                                SettingsReply reply) {
  if (Pending().normal >= kMaxPendingOperations) {
    std::move(reply).Run(SettingsUiError("Wait for the current store check."));
    return;
  }

  auto request = std::make_unique<network::ResourceRequest>();
  request->url = extension_urls::GetWebstoreItemSnippetURL(selected);
  request->method = "POST";
  request->headers.SetHeader("X-HTTP-Method-Override", "GET");
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->redirect_mode = network::mojom::RedirectMode::kError;
  auto loader = network::SimpleURLLoader::Create(std::move(request),
                                                kCatalogStoreAvailability);
  extensions::FetchItemSnippetRequest body;
  body.set_name(selected);
  loader->AttachStringForUpload(body.SerializeAsString(), "application/x-protobuf");
  loader->SetAllowHttpErrorResults(true);
  loader->SetTimeoutDuration(base::Seconds(4));
  auto factory =
      frame.GetStoragePartition()->GetURLLoaderFactoryForBrowserProcess();
  auto* request_loader = loader.get();
  auto routes = ActivePairedTabsRoutes(*window.GetProfile());
  const uint64_t sync_revision = routes ? routes->route_revision() : 0;
  ++Pending().normal;
  request_loader->DownloadHeadersOnly(
      factory.get(),
      base::BindOnce(
          [](std::unique_ptr<network::SimpleURLLoader>,
             content::WeakDocumentPtr document,
             base::WeakPtr<BrowserWindowInterface> expected,
             scoped_refptr<startup::WorkspaceWindowSession> session,
             scoped_refptr<sync::MagicanSyncRoutes> routes,
             uint64_t sync_revision,
             uint64_t engine_revision,
             uint64_t endpoint_generation,
             std::string id,
             SettingsReply reply,
             scoped_refptr<net::HttpResponseHeaders> headers) {
            --Pending().normal;
            auto* frame = document.AsRenderFrameHostIfValid();
            auto* window = frame ? WorkspaceSyncWindow(*frame) : nullptr;
            if (!window && frame) {
              window = PersonalSyncWindow(*frame);
            }
            if (!window || window != expected.get() ||
                engine_revision != settings::EngineRouteRevision() ||
                endpoint_generation != sync::GetLocalSyncEndpointGeneration() ||
                startup::WorkspaceSessionForWindow(*window) != session ||
                ActivePairedTabsRoutes(*window->GetProfile()) != routes) {
              std::move(reply).Run(SettingsUiError("The sign-in set changed."));
              return;
            }
            if (routes) {
              routes->Refresh();
              if (routes->route_revision() != sync_revision) {
                std::move(reply).Run(
                    SettingsUiError("The sign-in set changed."));
                return;
              }
            }
            Profile& profile = *window->GetProfile();
            auto* service = ExtensionSyncService::Get(&profile);
            const auto catalog =
                service && profile.GetPrefs()->GetBoolean(
                               syncer::prefs::kMagicanSyncExtensions) &&
                    WorkspaceSyncUnlocked(
                        profile, SyncServiceFactory::GetForProfile(&profile))
                    ? service->ReadMagicanCatalog()
                    : std::nullopt;
            if (!catalog || !std::ranges::contains(
                                *catalog, id,
                                &ExtensionSyncService::MagicanCatalogEntry::id)) {
              std::move(reply).Run(
                  SettingsUiError("This extension left the synced list."));
              return;
            }
            if (headers &&
                (headers->response_code() == net::HTTP_NOT_FOUND ||
                 headers->response_code() == net::HTTP_GONE)) {
              std::move(reply).Run(
                  base::DictValue().Set("ok", false).Set("unavailable", true));
              return;
            }
            // A failed metadata lookup is not evidence of retirement. Let the
            // store's normal listing and permission flow handle it.
            const GURL store_url(
                extension_urls::GetWebstoreItemDetailURLPrefix() + id);
            const bool opened = store_url.is_valid() &&
                                chrome::AddSelectedTabWithURL(
                                    window, store_url, ui::PAGE_TRANSITION_LINK);
            std::move(reply).Run(base::DictValue().Set("ok", opened));
          },
          std::move(loader), frame.GetWeakDocumentPtr(), window.GetWeakPtr(),
          startup::WorkspaceSessionForWindow(window),
          std::move(routes), sync_revision,
          settings::EngineRouteRevision(), sync::GetLocalSyncEndpointGeneration(),
          selected, std::move(reply)));
}

void RunVerifiedWorkspaceCatalog(content::RenderFrameHost& frame,
                                 BrowserWindowInterface& window,
                                 std::optional<std::string> selected,
                                 SettingsReply reply) {
  auto& profile = *window.GetProfile();
  auto* service = ExtensionSyncService::Get(&profile);
  const auto items =
      service && profile.GetPrefs()->GetBoolean(
                     syncer::prefs::kMagicanSyncExtensions) &&
                 WorkspaceSyncUnlocked(
                     profile, SyncServiceFactory::GetForProfile(&profile))
          ? service->ReadMagicanCatalog()
          : std::nullopt;
  if (!items) {
    std::move(reply).Run(
        SettingsUiError("This sign-in set's extension list is unavailable."));
    return;
  }
  if (selected) {
    if (!std::ranges::contains(
            *items, *selected,
            &ExtensionSyncService::MagicanCatalogEntry::id)) {
      std::move(reply).Run(
          SettingsUiError("This extension is no longer in the synced list."));
      return;
    }
    CheckExtensionStoreListing(frame, window, *selected, std::move(reply));
    return;
  }

  base::ListValue list;
  for (const auto& item : *items) {
    if (crx_file::id_util::IdIsValid(item.id)) {
      list.Append(base::DictValue()
                      .Set("id", item.id)
                      .Set("here", item.installed_here));
    }
  }
  std::move(reply).Run(
      base::DictValue().Set("ok", true).Set("items", std::move(list)));
}

void RunWorkspaceCatalogCommand(content::RenderFrameHost& frame,
                                bool open_store,
                                const base::DictValue& args,
                                SettingsReply reply) {
  auto* window = WorkspaceSyncWindow(frame);
  auto session = window ? startup::WorkspaceSessionForWindow(*window) : nullptr;
  const auto* set = args.FindString("set");
  const auto* selected = args.FindString("id");
  if (open_store && (!selected || !crx_file::id_util::IdIsValid(*selected))) {
    std::move(reply).Run(SettingsUiError("This extension ID is invalid."));
    return;
  }
  const std::string_view command =
      open_store ? "workspaceSyncOpenStoreItem" : "workspaceSyncExtensions";
  if (!window) {
    RunPersonalSyncTabsCommand(frame, command, args, std::move(reply));
    return;
  }
  if (auto routes = ActivePairedTabsRoutes(*window->GetProfile())) {
    RunPairedTabsCommand(frame, *window, /*tagged=*/true, std::move(routes),
                         command, args, std::move(reply));
    return;
  }
  if (!session || !set || *set != session->workspace().sign_in_set ||
      args.size() != (open_store ? 2u : 1u) ||
      (open_store && (!selected || !crx_file::id_util::IdIsValid(*selected))) ||
      Pending().normal >= kMaxPendingOperations) {
    std::move(reply).Run(
        SettingsUiError("This sign-in set's extension list is unavailable."));
    return;
  }
  const auto id =
      ActiveLocalSyncProfile(*window->GetProfile(), session->roster().engine);
  if (!id || session->workspace().sync_profile_id != id ||
      (open_store && !frame.ConsumeTransientUserActivation())) {
    std::move(reply).Run(
        SettingsUiError("Open Settings in this sign-in set's workspace."));
    return;
  }

  ++Pending().normal;
  auto [completed, refused] = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
          base::BindOnce(&ReadLocalSyncProfile, session, *id),
          base::BindOnce(
              &FinishWorkspaceCatalogCommand, frame.GetWeakDocumentPtr(),
              session, *id, sync::GetLocalSyncEndpointGeneration(),
              selected ? std::make_optional(*selected) : std::nullopt,
              std::move(completed)))) {
    Finish(
        false, std::move(refused),
        SettingsUiError("This sign-in set's extension list is unavailable."));
  }
}
#endif

void RunWorkspaceSyncCommand(content::RenderFrameHost& frame,
                             std::string_view command,
                             base::DictValue args,
                             SettingsReply reply) {
#if BUILDFLAG(ENABLE_EXTENSIONS)
  if (command == "workspaceSyncExtensions" ||
      command == "workspaceSyncOpenStoreItem") {
    RunWorkspaceCatalogCommand(frame, command == "workspaceSyncOpenStoreItem",
                               args, std::move(reply));
    return;
  }
#endif
  auto* window = WorkspaceSyncWindow(frame);
  if (window) {
    if (auto routes = ActivePairedTabsRoutes(*window->GetProfile())) {
      RunPairedTabsCommand(frame, *window, /*tagged=*/true, std::move(routes),
                           command, args, std::move(reply));
      return;
    }
  }
  auto session = window ? startup::WorkspaceSessionForWindow(*window) : nullptr;
  if (command == "workspaceSyncCurrentSet" && session && args.empty()) {
    if (!session->current() ||
        !startup::IsWorkspaceRosterCurrent(session->roster())) {
      std::move(reply).Run(SettingsUiError(kPairedTabsUnverified));
      return;
    }
    auto result = base::DictValue()
                      .Set("ok", true)
                      .Set("set", session->workspace().sign_in_set);
    const auto endpoint = sync::GetLocalSyncEndpoint();
    if (endpoint && url::Origin::Create(endpoint->origin)
                        .IsSameOriginWith(session->roster().engine)) {
      result.Set("currentDevice",
                 LocalEngineMac({session->roster().login_scope.principal,
                                 session->workspace().id}));
    }
    std::move(reply).Run(std::move(result));
    return;
  }
  const auto* set = args.FindString("set");
  const auto* type = args.FindString("type");
  const bool read = command == "workspaceSyncStatus";
  const bool write = command == "workspaceSyncSetType";
  const bool memory_write = command == "workspaceSyncSetHistoryMemory";
  const bool open_tabs = command == "workspaceSyncOpenTabs";
  const bool show_code = command == "workspaceSyncShowCode";
  const bool open_set = command == "workspaceSyncOpenSet";
  const bool reset_code = command == "workspaceSyncResetCode";
  const auto enabled = args.FindBool("on");
  const auto selection = std::ranges::find(
      kWorkspaceSyncTypes, type ? std::string_view(*type) : std::string_view(),
      &WorkspaceSyncType::name);
  const auto row =
      session && set ? std::ranges::find_if(
                           session->roster().rows, [&](const auto& candidate) {
                             return candidate.sign_in_set == *set;
                           })
                     : std::vector<startup::WorkspaceRow>::const_iterator{};
  const bool on_roster =
      session && set && row != session->roster().rows.end();
  if (!session || !on_roster ||
      (!read && !write && !memory_write && !open_tabs && !show_code &&
       !open_set && !reset_code) ||
      args.size() != (write          ? 3u
                      : memory_write ? 2u
                                     : 1u) ||
      (write && (selection == std::end(kWorkspaceSyncTypes) || !enabled)) ||
      (memory_write && !enabled) || Pending().normal >= kMaxPendingOperations) {
    std::move(reply).Run(
        SettingsUiError("Open Settings in this sign-in set's workspace."));
    return;
  }
  if (open_set) {
    if (!frame.ConsumeTransientUserActivation()) {
      std::move(reply).Run(SettingsUiError("Could not open this sign-in set."));
      return;
    }
    auto roster = session->roster();
    const std::string workspace_id = row->id;
    std::move(reply).Run(base::DictValue().Set("ok", true));
    magican::ActivateWorkspace(*window, std::move(roster), workspace_id);
    return;
  }
  auto* target_profile = window->GetProfile();
  if (*set != session->workspace().sign_in_set) {
    auto* manager = g_browser_process->profile_manager();
    const auto directory = ResolveSignInSetProfileDirectory(
        g_browser_process->local_state()->GetDict(
            prefs::kMagicanWorkspaceProfiles),
        session->roster().login_scope.principal, *set);
    target_profile = nullptr;
    if (manager && directory) {
      const auto path = manager->user_data_dir().Append(
          base::FilePath::FromUTF8Unsafe(*directory));
      auto* entry = manager->GetProfileAttributesStorage()
                        .GetProfileAttributesWithPath(path);
      if (entry && !entry->IsSigninRequired()) {
        target_profile = manager->GetProfileByPath(path);
      }
    }
  }
  if (!target_profile) {
    if (read) {
      std::move(reply).Run(
          base::DictValue()
              .Set("ok", true)
              .Set("set", *set)
              .Set("available", false)
              .Set("supported", base::ListValue())
              .Set("enabled", base::ListValue())
              .Set("locked", true)
              .Set("preferencesOnly", true)
              .Set("historyIntoMemory", false)
              .Set("historyIntoMemorySupported", false));
    } else {
      std::move(reply).Run(
          SettingsUiError("This sign-in set is not on this Mac."));
    }
    return;
  }
  if ((show_code || reset_code) && *set != session->workspace().sign_in_set) {
    auto error = SettingsUiError(
        "Open this sign-in set's window to show or reset its sync code.");
    error.Set("open_set_window", true);
    std::move(reply).Run(std::move(error));
    return;
  }
  auto& profile = *target_profile;
  const auto id =
      ActiveLocalSyncProfile(profile, session->roster().engine);
  const auto& prefs = *profile.GetPrefs();
  if (read && !id && prefs.GetBoolean(sync::kFreshSetApplyPendingPref)) {
    const auto staged = sync::ReadSyncSettings(prefs);
    const auto& roster_id = row->sync_profile_id;
    // A fresh profile stages its prefs after SyncService was built. Until
    // relaunch, only its exact authenticated roster pin can supply a cue.
    if (staged && staged->route == sync::SyncRoute::kLocal && roster_id &&
        staged->sync_profile_id == *roster_id) {
      std::move(reply).Run(base::DictValue()
                               .Set("ok", true)
                               .Set("set", *set)
                               .Set("supported", base::ListValue())
                               .Set("enabled", base::ListValue())
                               .Set("locked", true)
                               .Set("needsSignIn", true)
                               .Set("preferencesOnly", true)
                               .Set("historyIntoMemory", false)
                               .Set("historyIntoMemorySupported", false));
      return;
    }
  }
  if (!id || (!read && !frame.ConsumeTransientUserActivation())) {
    std::move(reply).Run(SettingsUiError(
        "This Mac has no active local sync for this sign-in set."));
    return;
  }
  base::DictValue change;
  if (write) {
    change.Set(selection->field, *enabled);
  }
  const uint64_t endpoint_generation = sync::GetLocalSyncEndpointGeneration();
  if (reset_code) {
    const auto& roster_id = row->sync_profile_id;
    if (!roster_id || *roster_id != *id || Pending().authorization) {
      std::move(reply).Run(
          SettingsUiError("This sign-in set's reset is unavailable."));
      return;
    }
    const bool may_start = WorkspaceSyncUnlocked(
        profile, SyncServiceFactory::GetForProfile(&profile));
    auto live =
        PackagedLoginDocument::GetOrCreateForCurrentDocument(&frame)->live;
    Pending().authorization = true;
    auto [task_reply, refused_reply] =
        base::SplitOnceCallback(std::move(reply));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
            base::BindOnce(&RotateWorkspaceSyncCode, session, std::move(live),
                           may_start, *id),
            base::BindOnce(&FinishWorkspaceSyncRotation,
                           frame.GetWeakDocumentPtr(), session, *id,
                           endpoint_generation, std::move(task_reply)))) {
      Finish(true, std::move(refused_reply),
             SettingsUiError("This sign-in set's reset is unavailable."));
    }
    return;
  }
  if (show_code) {
    if (!WorkspaceSyncUnlocked(
            *target_profile,
            SyncServiceFactory::GetForProfile(target_profile))) {
      std::move(reply).Run(SettingsUiError(
          "This sync code is unavailable while sync is locked or off."));
      return;
    }
    ++Pending().normal;
    sync::GetSyncCode(
        *target_profile, base::BindOnce(
                             &AuthorizeWorkspaceSyncCode,
                             frame.GetWeakDocumentPtr(), session, *id,
                             endpoint_generation, std::move(reply)));
    return;
  }
  ++Pending().normal;
  auto replies = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
          base::BindOnce(
              [](scoped_refptr<startup::WorkspaceWindowSession> window_session,
                 std::string workspace_id, std::string sign_in_set,
                 std::string id) {
                // Route reads and consent writes under the selected set's own
                // enrolled window session, never the initiating set's bearer.
                auto target_session = window_session;
                if (workspace_id != window_session->workspace().id) {
                  target_session = startup::MintWorkspaceWindowSession(
                      window_session->roster(), workspace_id);
                }
                if (!target_session) {
                  return std::optional<LocalWorkspaceSyncProfile>();
                }
                return ReadLocalSyncProfile(std::move(target_session),
                                            std::move(sign_in_set), id);
              },
              session, row->id, row->sign_in_set, *id),
          base::BindOnce(
              [](content::WeakDocumentPtr document,
                 scoped_refptr<startup::WorkspaceWindowSession> session,
                 std::string workspace_id, std::string set, std::string id,
                 uint64_t endpoint_generation, bool read, bool open_tabs,
                 std::optional<bool> memory_choice, base::DictValue change,
                 SettingsReply reply,
                 std::optional<LocalWorkspaceSyncProfile> local_profile) {
                --Pending().normal;
                auto* frame = document.AsRenderFrameHostIfValid();
                auto* window = frame ? WorkspaceSyncWindow(*frame) : nullptr;
                auto* manager =
                    g_browser_process ? g_browser_process->profile_manager()
                                      : nullptr;
                Profile* target_profile = nullptr;
                if (manager && set == session->workspace().sign_in_set) {
                  target_profile = window ? window->GetProfile() : nullptr;
                } else if (manager) {
                  const auto directory = ResolveSignInSetProfileDirectory(
                      g_browser_process->local_state()->GetDict(
                          prefs::kMagicanWorkspaceProfiles),
                      session->roster().login_scope.principal, set);
                  if (directory) {
                    target_profile = manager->GetProfileByPath(
                        manager->user_data_dir().Append(
                            base::FilePath::FromUTF8Unsafe(*directory)));
                  }
                }
                if (!local_profile || !window || !target_profile ||
                    startup::WorkspaceSessionForWindow(*window) != session ||
                    sync::GetLocalSyncEndpointGeneration() !=
                        endpoint_generation ||
                    ActiveLocalSyncProfile(*target_profile,
                                           session->roster().engine) != id) {
                  std::move(reply).Run(SettingsUiError(
                      "This sign-in set's sync profile could not be "
                      "verified."));
                  return;
                }
                const bool tabs_binding_matches =
                    local_profile->tabs_binding_matches;
                if (!tabs_binding_matches &&
                    (open_tabs || change.FindBool("tabs").value_or(false) ||
                     change.FindBool("passwords").has_value() ||
                     change.FindBool("extensions").has_value())) {
                  std::move(reply).Run(
                      SettingsUiError("This sign-in set's sync profile could "
                                      "not be verified."));
                  return;
                }
                const auto& profile_row = local_profile->row;
                auto& profile = *target_profile;
                const auto& prefs = *profile.GetPrefs();
                const auto* sync_service =
                    SyncServiceFactory::GetForProfile(&profile);
                const bool unlocked =
                    WorkspaceSyncUnlocked(profile, sync_service);
                const auto* sync_settings =
                    sync_service ? sync_service->GetUserSettings() : nullptr;
                const auto history = GetWorkspaceSyncHistoryState(
                    sync_settings ? sync_settings->GetAllEncryptedDataTypes()
                                  : syncer::DataTypeSet(),
                    unlocked,
                    prefs.GetBoolean(syncer::prefs::kMagicanSyncHistory));
                const bool memory_supported =
                    profile_row.FindBool("history_memory_supported")
                        .value_or(false);
                if (memory_choice) {
                  const auto* binding =
                      profile_row.FindDict("sign_in_binding");
                  const auto* binding_set =
                      binding ? binding->FindString("sign_in_set") : nullptr;
                  if (!memory_supported || !binding_set ||
                      *binding_set != set ||
                      (*memory_choice && !history.enabled)) {
                    std::move(reply).Run(
                        SettingsUiError("Encrypted History memory is "
                                        "unavailable for this sign-in set."));
                    return;
                  }
                  auto [task_reply, refused_reply] =
                      base::SplitOnceCallback(std::move(reply));
                  ++Pending().normal;
                  if (!base::ThreadPool::PostTaskAndReplyWithResult(
                          FROM_HERE,
                          {base::MayBlock(), base::WithBaseSyncPrimitives()},
                          base::BindOnce(
                              [](scoped_refptr<startup::WorkspaceWindowSession>
                                     window_session,
                                 std::string workspace_id, std::string id,
                                 base::DictValue binding, bool choice) {
                                auto target_session = window_session;
                                if (workspace_id != window_session->workspace().id) {
                                  target_session =
                                      startup::MintWorkspaceWindowSession(
                                          window_session->roster(),
                                          workspace_id);
                                }
                                return target_session &&
                                       SetWorkspaceHistoryMemory(
                                           std::move(target_session), id,
                                           std::move(binding), choice);
                              },
                              session, workspace_id, id, binding->Clone(),
                              *memory_choice),
                          base::BindOnce(&FinishWorkspaceHistoryMemory,
                                         document, session,
                                         target_profile->GetPath(), id,
                                         endpoint_generation,
                                         std::move(task_reply)))) {
                    Finish(false, std::move(refused_reply),
                           SettingsUiError("Could not change this sign-in "
                                           "set's History permission."));
                  }
                  return;
                }
                if (read) {
                  base::ListValue supported;
                  base::ListValue enabled;
                  for (const auto& type : kWorkspaceSyncTypes) {
                    if (!tabs_binding_matches &&
                        (type.name == "tabs" || type.name == "passwords" ||
                         type.name == "extensions")) {
                      continue;
                    }
                    const bool is_history = type.name == "history";
                    if (!is_history || history.supported) {
                      supported.Append(type.name);
                    }
                    bool type_unlocked = type.name == "passwords"
                                                   ? CanEnableWorkspacePasswords(
                                                         unlocked, sync_service)
                                                   : unlocked;
#if BUILDFLAG(ENABLE_EXTENSIONS)
                    if (type.name == "extensions") {
                      type_unlocked = CanEnableWorkspaceExtensions(unlocked, sync_service);
                    }
#endif
                    if (is_history ? history.enabled
                                   : type_unlocked && prefs.GetBoolean(type.pref)) {
                      enabled.Append(type.name);
                    }
                  }
                  std::move(reply).Run(
                      base::DictValue()
                          .Set("ok", true)
                          .Set("set", set)
                          .Set("available", true)
                          .Set("supported", std::move(supported))
                          .Set("enabled", std::move(enabled))
                          .Set("locked", !unlocked)
                          .Set(
                              "needsSignIn",
                              prefs.GetBoolean(sync::kFreshSetApplyPendingPref))
                          .Set("preferencesOnly", true)
                          .Set("resetAvailable",
                               tabs_binding_matches &&
                                   session->workspace().sync_profile_id == id)
                          .Set("historyIntoMemory",
                               memory_supported &&
                                   profile_row.FindBool("history_into_memory")
                                       .value_or(false))
                          .Set("historyIntoMemorySupported", memory_supported));
                  return;
                }
#if BUILDFLAG(ENABLE_EXTENSIONS)
                if (const auto extensions = change.FindBool("extensions")) {
                  SetWorkspaceExtensions(profile, sync_service, unlocked,
                                         *extensions, std::move(reply));
                  return;
                }
#endif
                if (const auto passwords = change.FindBool("passwords")) {
                  SetWorkspacePasswords(profile, sync_service, unlocked,
                                        *passwords, std::move(reply));
                  return;
                }
                if (const auto history_enabled = change.FindBool("history")) {
                  if (*history_enabled && !history.can_enable) {
                    std::move(reply).Run(SettingsUiError(
                        "Encrypted History sync is unavailable."));
                    return;
                  }
                  profile.GetPrefs()->SetBoolean(
                      syncer::prefs::kMagicanSyncHistory, *history_enabled);
                  std::move(reply).Run(base::DictValue().Set("ok", true));
                  return;
                }
                if (!unlocked ||
                    (open_tabs && !prefs.GetBoolean(sync::kSyncTabsPref))) {
                  std::move(reply).Run(SettingsUiError(
                      "This sync control is unavailable while sync is locked or off."));
                  return;
                }
                if (open_tabs) {
                  std::move(reply).Run(base::DictValue().Set("ok", true));
                  chrome::ShowHistorySubPage(
                      window, chrome::kChromeUIHistorySyncedTabs);
                  return;
                }
                if (const auto bookmarks = change.FindBool("bookmarks")) {
                  profile.GetPrefs()->SetBoolean(sync::kSyncBookmarksPref,
                                                 *bookmarks);
                }
                if (const auto tabs = change.FindBool("tabs")) {
                  profile.GetPrefs()->SetBoolean(sync::kSyncTabsPref, *tabs);
                }
                if (const auto preferences = change.FindBool("preferences")) {
                  profile.GetPrefs()->SetBoolean(sync::kSyncPreferencesPref,
                                                 *preferences);
                }
                std::move(reply).Run(base::DictValue().Set("ok", true));
              },
              frame.GetWeakDocumentPtr(), session, row->id, *set, *id,
              endpoint_generation, read, open_tabs,
              memory_write ? enabled : std::nullopt,
              std::move(change), std::move(replies.first)))) {
    --Pending().normal;
    std::move(replies.second)
        .Run(SettingsUiError("Local sync status could not be checked. Refresh "
                             "this sign-in set to try again."));
  }
}

base::DictValue WorkspaceAuthorityChanged() {
  return SettingsUiError("Workspace authorization changed")
      .Set("error_code", "workspace_authority_changed");
}

base::DictValue WorkspaceRequestUnavailable() {
  return SettingsUiError("Workspace request is unavailable")
      .Set("error_code", "workspace_request_unavailable");
}

std::optional<std::string> WorkspaceChatSessionId(
    const content::RenderFrameHost& frame) {
  const GURL& document = frame.GetLastCommittedURL();
  const auto path = document.path();
  if (path != "/chat" && path != "/chat/" &&
      !(path.starts_with("/t/") &&
        (path.ends_with("/chat") || path.ends_with("/chat/")))) {
    return std::nullopt;
  }
  std::optional<std::string> session;
  bool has_drop = false;
  for (net::QueryIterator it(document); !it.IsAtEnd(); it.Advance()) {
    if (it.GetKey() == "session" && !session) {
      session = it.GetUnescapedValue();
    } else if (it.GetKey() == "drop" && !has_drop) {
      const auto drop = it.GetUnescapedValue();
      if (drop.empty() || drop.size() > 160 ||
          !std::ranges::all_of(drop, [](char c) {
            return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_';
          })) {
        return std::nullopt;
      }
      has_drop = true;
    } else {
      return std::nullopt;
    }
  }
  if (!session || session->empty() || session->size() > 256 ||
      session->front() == '.' || !std::ranges::all_of(*session, [](char c) {
        return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_' || c == '.';
      })) {
    return std::nullopt;
  }
  return session;
}

struct WorkspaceUploadStage {
  scoped_refptr<startup::WorkspaceWindowSession> session;
  std::string session_id;
  std::string turn_id;
  std::string upload_id;
  std::string receipt;
  std::string display_name;
  std::string media_type;
  int byte_count = 0;
  base::Time expiry;
};

void CancelWorkspaceUpload(WorkspaceUploadStage stage) {
  if (!stage.session || !stage.session->current()) {
    return;
  }
  const std::string path = base::StrCat(
      {"/api/magician/v2/chat/sessions/", stage.session_id, "/turns/",
       stage.turn_id, "/bound-uploads/", stage.upload_id});
  base::ThreadPool::PostTask(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(
          [](scoped_refptr<startup::WorkspaceWindowSession> session,
             std::string path) { session->Request("DELETE", path, {}); },
          std::move(stage.session), path));
}

std::string SafeWorkspaceUploadDisplayName(const base::FilePath& path) {
  std::string name = path.BaseName().AsUTF8Unsafe();
  std::string sanitized;
  sanitized.reserve(name.size());
  for (unsigned char c : name) {
    if (c >= 0x20 && c != 0x7f && c != '/' && c != '\\') {
      sanitized.push_back(static_cast<char>(c));
    }
  }
  std::string truncated;
  base::TruncateUTF8ToByteSize(sanitized, 120, &truncated);
  return truncated;
}

std::optional<int64_t> ReadUnixMilliseconds(const base::DictValue& value,
                                            std::string_view key) {
  const base::Value* field = value.Find(key);
  if (!field) {
    return std::nullopt;
  }
  if (field->is_int()) {
    return field->GetInt();
  }
  if (!field->is_double()) {
    return std::nullopt;
  }
  const double number = field->GetDouble();
  if (!std::isfinite(number) || number < 0 || number >= 0x1p63 ||
      std::floor(number) != number) {
    return std::nullopt;
  }
  return static_cast<int64_t>(number);
}

std::optional<WorkspaceUploadStage> UploadWorkspaceFile(
    scoped_refptr<startup::WorkspaceWindowSession> session,
    std::string session_id,
    std::string turn_id,
    base::FilePath path) {
  constexpr int kMaxFileBytes = 4 * 1024 * 1024;
  const auto file_size = base::GetFileSize(path);
  std::string bytes;
  const std::string display_name = SafeWorkspaceUploadDisplayName(path);
  if (!session || !session->current() || display_name.empty() || !file_size ||
      *file_size <= 0 || *file_size > kMaxFileBytes ||
      !base::ReadFileToStringWithMaxSize(path, &bytes, kMaxFileBytes) ||
      bytes.size() != static_cast<size_t>(*file_size)) {
    return std::nullopt;
  }
  const std::string upload_id =
      base::Uuid::GenerateRandomV4().AsLowercaseString();
  const std::string slot_path =
      base::StrCat({"/api/magician/v2/chat/sessions/", session_id, "/turns/",
                    turn_id, "/bound-upload-slots"});
  auto slot_body =
      base::WriteJson(base::DictValue()
                          .Set("upload_id", upload_id)
                          .Set("display_name", display_name)
                          .Set("byte_count", static_cast<int>(*file_size)));
  auto slot = slot_body
                  ? session->Request("POST", slot_path, std::move(*slot_body))
                  : std::nullopt;
  auto slot_reply =
      slot && (slot->status == 200 || slot->status == 201) &&
              slot->body.size() <= 4096
          ? base::JSONReader::ReadDict(slot->body, base::JSON_PARSE_RFC)
          : std::nullopt;
  const std::string* capability =
      slot_reply ? slot_reply->FindString("upload_capability") : nullptr;
  const auto slot_expiry_ms =
      slot_reply ? ReadUnixMilliseconds(*slot_reply, "expires_at_ms")
                 : std::nullopt;
  const base::Time now = base::Time::Now();
  const base::Time slot_expiry =
      slot_expiry_ms
          ? base::Time::FromMillisecondsSinceUnixEpoch(*slot_expiry_ms)
          : base::Time();
  if (!slot_reply || slot_reply->size() != 2 || !capability ||
      capability->empty() || capability->size() > 512 || !slot_expiry_ms ||
      slot_expiry <= now || slot_expiry > now + base::Minutes(15) ||
      slot_expiry > session->expiry() || !session->current()) {
    WorkspaceUploadStage cleanup;
    cleanup.session = session;
    cleanup.session_id = session_id;
    cleanup.turn_id = turn_id;
    cleanup.upload_id = upload_id;
    CancelWorkspaceUpload(std::move(cleanup));
    return std::nullopt;
  }
  std::string encoded;
  base::Base64Encode(bytes, &encoded);
  const std::string upload_path =
      base::StrCat({"/api/magician/v2/chat/sessions/", session_id, "/turns/",
                    turn_id, "/bound-uploads/", upload_id});
  auto upload_body =
      base::WriteJson(base::DictValue()
                          .Set("upload_capability", *capability)
                          .Set("content_base64", std::move(encoded)));
  auto uploaded = upload_body ? session->Request("PUT", upload_path,
                                                 std::move(*upload_body))
                              : std::nullopt;
  auto upload_reply =
      uploaded && uploaded->status == 201 && uploaded->body.size() <= 4096
          ? base::JSONReader::ReadDict(uploaded->body, base::JSON_PARSE_RFC)
          : std::nullopt;
  const std::string* receipt =
      upload_reply ? upload_reply->FindString("attachment_receipt") : nullptr;
  const std::string* returned_name =
      upload_reply ? upload_reply->FindString("display_name") : nullptr;
  const std::string* media_type =
      upload_reply ? upload_reply->FindString("media_type") : nullptr;
  const auto returned_size =
      upload_reply ? upload_reply->FindInt("byte_count") : std::nullopt;
  const auto expiry_ms =
      upload_reply ? ReadUnixMilliseconds(*upload_reply, "expires_at_ms")
                   : std::nullopt;
  const base::Time expiry =
      expiry_ms ? base::Time::FromMillisecondsSinceUnixEpoch(*expiry_ms)
                : base::Time();
  const base::Time after_upload = base::Time::Now();
  if (!upload_reply || upload_reply->size() != 5 || !receipt ||
      receipt->empty() || receipt->size() > 512 || !returned_name ||
      *returned_name != display_name || !media_type || media_type->empty() ||
      media_type->size() > 128 || !returned_size ||
      *returned_size != static_cast<int>(*file_size) || !expiry_ms ||
      expiry <= after_upload || expiry > slot_expiry ||
      expiry > session->expiry() || !session->current()) {
    WorkspaceUploadStage cleanup;
    cleanup.session = session;
    cleanup.session_id = session_id;
    cleanup.turn_id = turn_id;
    cleanup.upload_id = upload_id;
    CancelWorkspaceUpload(std::move(cleanup));
    return std::nullopt;
  }
  return WorkspaceUploadStage{std::move(session),
                              std::move(session_id),
                              std::move(turn_id),
                              upload_id,
                              *receipt,
                              *returned_name,
                              *media_type,
                              *returned_size,
                              expiry};
}

struct PairedStagedFile {
  base::Uuid upload;
  std::string receipt;
  std::string name;
  int byte_count;
};

std::optional<PairedStagedFile> StagePairedChatFile(
    PairedChatPin pin,
    scoped_refptr<startup::CustodyLiveness> live,
    std::string session,
    base::Uuid turn,
    base::FilePath path) {
  constexpr int kMaxBytes = 4 * 1024 * 1024;
  const auto name = SafeWorkspaceUploadDisplayName(path);
  const auto size = base::GetFileSize(path);
  std::string bytes;
  if (!live->data.load() || name.empty() || !size || *size < 1 ||
      *size > kMaxBytes ||
      !base::ReadFileToStringWithMaxSize(path, &bytes, kMaxBytes) ||
      bytes.size() != static_cast<size_t>(*size)) {
    return std::nullopt;
  }
  const auto upload = base::Uuid::GenerateRandomV4();
  auto opened =
      PairedChatAttachment(pin, *live, session, turn, upload,
                           base::DictValue()
                               .Set("action", "open")
                               .Set("display_name", name)
                               .Set("byte_count", static_cast<int>(*size)));
  const auto* capability =
      opened ? opened->FindString("upload_capability") : nullptr;
  if (capability && !capability->empty() && capability->size() <= 512) {
    auto stage = PairedChatAttachment(
        pin, *live, session, turn, upload,
        base::DictValue()
            .Set("action", "upload")
            .Set("upload_capability", *capability)
            .Set("content_base64", base::Base64Encode(bytes)));
    const auto* receipt =
        stage ? stage->FindString("attachment_receipt") : nullptr;
    const auto* returned_name =
        stage ? stage->FindString("display_name") : nullptr;
    if (receipt && !receipt->empty() && receipt->size() <= 512 &&
        returned_name && *returned_name == name &&
        stage->FindInt("byte_count") == static_cast<int>(*size)) {
      return PairedStagedFile{upload, *receipt, name, static_cast<int>(*size)};
    }
  }
  PairedChatAttachment(pin, *live, session, turn, upload,
                       base::DictValue().Set("action", "cancel"));
  return std::nullopt;
}

std::optional<PairedChatPin> CurrentPairedChat(
    content::RenderFrameHost& frame) {
  auto* window = ReadyPackagedWorkspaceWindow(frame);
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  if (!window || !contents || !window->IsActive() ||
      window->GetTabStripModel()->GetActiveWebContents() != contents ||
      !IsPairedProductLanding(frame.GetLastCommittedURL()) ||
      contents->GetVisibility() != content::Visibility::VISIBLE ||
      magican::NoAiTab(contents)) {
    return std::nullopt;
  }
  auto* paired = PairedProductWindow::For(*window);
  return paired ? paired->PinChat() : std::nullopt;
}

class PairedChatDraft final : public content::DocumentUserData<PairedChatDraft>,
                              public content::WebContentsObserver,
                              private ui::SelectFileDialog::Listener {
 public:
  ~PairedChatDraft() override {
    Retire();
    if (pick_reply_) {
      --Pending().normal;
    }
  }

  void Run(content::RenderFrameHost& frame,
           std::string_view command,
           const base::DictValue& args,
           SettingsReply reply) {
    const auto* session = args.FindString("sessionId");
    const auto* turn_id = args.FindString("turnId");
    const bool send = command == "workspacePairedProductSend";
    const auto* text = send ? args.FindString("text") : nullptr;
    const auto* offered = send ? args.FindList("attachments") : nullptr;
    const auto turn =
        turn_id ? base::Uuid::ParseLowercase(*turn_id) : base::Uuid();
    const bool valid_draft =
        session && !session->empty() && session->size() <= 128 &&
        std::ranges::all_of(*session,
                            [](char c) {
                              return base::IsAsciiAlphaNumeric(c) || c == '-' ||
                                     c == '_';
                            }) &&
        turn_id && turn_id->size() == 36 && (*turn_id)[14] == '4' &&
        turn.is_valid();
    const bool already_attempted =
        valid_draft && pending_text_ && session_ == *session && turn_ == turn;
    auto pin = CurrentPairedChat(frame);
    if (!pin || !valid_draft || (already_attempted && !SameAccess(*pin)) ||
        args.size() != (send ? 4u : 2u) ||
        (send && (!text || text->empty() || text->size() > 4096 || !offered ||
                  offered->size() > 3)) ||
        pick_reply_ || sending_ || Pending().normal >= kMaxPendingOperations ||
        !frame.ConsumeTransientUserActivation()) {
      if (send && valid_draft && !already_attempted && !sending_) {
        std::move(reply).Run(
            PairedChatSendRefused(*session, turn, "unavailable"));
      } else {
        std::move(reply).Run(WorkspaceRequestUnavailable());
      }
      return;
    }
    if (!pin_ || !SameAccess(*pin) || session_ != *session || turn_ != turn) {
      Retire();
      pin_ = std::move(pin);
      session_ = *session;
      turn_ = turn;
    }
    if (!live_ || !live_->data.load()) {
      live_ =
          base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);
    }

    if (send) {
      base::ListValue receipts;
      std::set<std::string> seen;
      for (const auto& value : *offered) {
        const auto* handle = value.GetIfString();
        const auto it = handle ? staged_.find(*handle) : staged_.end();
        if (it == staged_.end() || !seen.insert(*handle).second) {
          std::move(reply).Run(
              already_attempted ? WorkspaceRequestUnavailable()
                                : PairedChatSendRefused(*session, turn,
                                                        "attachments_retired"));
          return;
        }
        receipts.Append(it->second);
      }
      Send(*text, std::move(receipts), std::move(reply));
      return;
    }

    if (staged_.size() >= 3 || pending_text_) {
      std::move(reply).Run(WorkspaceRequestUnavailable());
      return;
    }
    pick_reply_ = std::move(reply);
    ++Pending().normal;
    dialog_ = ui::SelectFileDialog::Create(this, nullptr);
    if (!dialog_) {
      FinishPick(WorkspaceRequestUnavailable());
      return;
    }
    ui::SelectFileDialog::FileTypeInfo types;
    dialog_->SelectFile(ui::SelectFileDialog::SELECT_OPEN_FILE, u"",
                        base::FilePath(), &types, 0, "",
                        web_contents()->GetTopLevelNativeWindow());
  }

 private:
  friend class content::DocumentUserData<PairedChatDraft>;
  explicit PairedChatDraft(content::RenderFrameHost* frame)
      : DocumentUserData(frame),
        WebContentsObserver(content::WebContents::FromRenderFrameHost(frame)),
        document_(frame->GetWeakDocumentPtr()),
        no_ai_(magican::ObserveNoAiTabChanges(base::BindRepeating(
            [](PairedChatDraft* draft,
               base::WeakPtr<content::WebContents> contents) {
              if (contents && contents.get() == draft->web_contents() &&
                  magican::NoAiTab(contents.get())) {
                draft->Deactivate();
              }
            },
            base::Unretained(this)))) {
    if (auto* tab = tabs::TabInterface::MaybeGetFromContents(web_contents())) {
      deactivation_ = tab->RegisterWillDeactivate(
          base::BindRepeating([](PairedChatDraft* draft,
                                 tabs::TabInterface*) { draft->Deactivate(); },
                              base::Unretained(this)));
      detachment_ = tab->RegisterWillDetach(base::BindRepeating(
          [](PairedChatDraft* draft, tabs::TabInterface*,
             tabs::TabInterface::DetachReason) { draft->Deactivate(); },
          base::Unretained(this)));
    }
    if (auto* window = ReadyPackagedWorkspaceWindow(*frame)) {
      inactive_ = window->RegisterDidBecomeInactive(base::BindRepeating(
          [](PairedChatDraft* draft, BrowserWindowInterface*) {
            // The chooser is already modal to this window. FileSelected
            // checks the live browser authority before reading its choice.
            if (!draft->dialog_) {
              draft->Deactivate();
            }
          },
          base::Unretained(this)));
    }
  }

  bool SameAccess(const PairedChatPin& current) const {
    return pin_ && current.window == pin_->window &&
           current.request == pin_->request &&
           current.grant->pairing_revision() ==
               pin_->grant->pairing_revision() &&
           current.grant->secret() == pin_->grant->secret() &&
           current.window_live == pin_->window_live;
  }

  bool Current() const {
    auto* frame = document_.AsRenderFrameHostIfValid();
    auto pin = frame ? CurrentPairedChat(*frame) : std::nullopt;
    return live_ && live_->data.load() && pin && SameAccess(*pin);
  }

  void Send(std::string text, base::ListValue receipts, SettingsReply reply) {
    if (pending_text_ &&
        (*pending_text_ != text || pending_receipts_ != receipts)) {
      std::move(reply).Run(WorkspaceRequestUnavailable());
      return;
    }
    if (verified_refusal_) {
      auto refusal = std::move(*verified_refusal_);
      ClearSendAttempt();
      std::move(reply).Run(std::move(refusal));
      return;
    }
    const bool retry = pending_text_.has_value();
    pending_text_ = text;
    pending_receipts_ = receipts.Clone();
    sending_ = true;
    ++Pending().normal;
    auto [done, refused] = base::SplitOnceCallback(std::move(reply));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
            base::BindOnce(
                [](PairedChatPin pin,
                   scoped_refptr<startup::CustodyLiveness> live,
                   std::string session, base::Uuid turn, std::string text,
                   base::ListValue receipts) {
                  return EnqueuePairedChat(pin, *live, session, turn,
                                           std::move(text),
                                           std::move(receipts));
                },
                *pin_, live_, session_, turn_, std::move(text),
                std::move(receipts)),
            base::BindOnce(
                [](base::WeakPtr<PairedChatDraft> draft, bool retry,
                   SettingsReply finished,
                   std::optional<base::DictValue> result) {
                  if (!draft) {
                    Finish(false, std::move(finished),
                           WorkspaceRequestUnavailable());
                    return;
                  }
                  draft->sending_ = false;
                  const bool current = draft->Current();
                  const auto* outcome =
                      result ? result->FindString("outcome") : nullptr;
                  if (outcome && *outcome == "refused") {
                    // A retry can be refused while an earlier request remains
                    // unconfirmed. Only a first attempt can close with no send.
                    if (retry) {
                      result.reset();
                    } else if (current) {
                      draft->ClearSendAttempt();
                    } else {
                      draft->verified_refusal_ = std::move(result);
                      result.reset();
                    }
                  }
                  if (!current || !result) {
                    Finish(false, std::move(finished),
                           WorkspaceRequestUnavailable());
                    return;
                  }
                  // Keep an accepted payload pinned because its receipt may
                  // be lost on the way back to the renderer.
                  Finish(false, std::move(finished), std::move(*result));
                },
                weak_factory_.GetWeakPtr(), retry, std::move(done)))) {
      sending_ = false;
      if (retry) {
        Finish(false, std::move(refused), WorkspaceRequestUnavailable());
      } else {
        ClearSendAttempt();
        Finish(false, std::move(refused),
               PairedChatSendRefused(session_, turn_, "unavailable"));
      }
    }
  }

  void ClearSendAttempt() {
    pending_text_.reset();
    pending_receipts_.clear();
    verified_refusal_.reset();
  }

  void FileSelected(const ui::SelectedFileInfo& file, int index) override {
    if (index != 0 || !Current()) {
      FinishPick(WorkspaceRequestUnavailable());
      return;
    }
    auto path = file.path();
    CloseDialog();
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
            base::BindOnce(&StagePairedChatFile, *pin_, live_, session_, turn_,
                           std::move(path)),
            base::BindOnce(&PairedChatDraft::OnStaged,
                           weak_factory_.GetWeakPtr(), live_))) {
      FinishPick(WorkspaceRequestUnavailable());
    }
  }

  void MultiFilesSelected(
      const std::vector<ui::SelectedFileInfo>& files) override {
    if (files.size() == 1) {
      FileSelected(files.front(), 0);
    } else {
      FinishPick(WorkspaceRequestUnavailable());
    }
  }

  void FileSelectionCanceled() override {
    FinishPick(base::DictValue().Set("ok", true).Set("cancelled", true));
  }

  void OnStaged(scoped_refptr<startup::CustodyLiveness> source,
                std::optional<PairedStagedFile> file) {
    if (source != live_) {
      return;
    }
    if (!file || !Current()) {
      FinishPick(WorkspaceRequestUnavailable());
      return;
    }
    const auto id = file->upload.AsLowercaseString();
    staged_.emplace(id, std::move(file->receipt));
    FinishPick(base::DictValue()
                   .Set("ok", true)
                   .Set("handle", id)
                   .Set("displayName", file->name)
                   .Set("byteCount", file->byte_count));
  }

  void CloseDialog() {
    if (dialog_) {
      dialog_->ListenerDestroyed();
      dialog_.reset();
    }
  }

  void FinishPick(base::DictValue result) {
    CloseDialog();
    if (pick_reply_) {
      Finish(false, std::move(pick_reply_), std::move(result));
    }
  }

  void Retire() {
    if (live_) {
      live_->data.store(false);
    }
    pin_.reset();
    staged_.clear();
    ClearSendAttempt();
    CloseDialog();
  }

  void Deactivate() {
    if (live_) {
      live_->data.store(false);
    }
    FinishPick(WorkspaceRequestUnavailable());
  }

  void DidStartNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame()) {
      Deactivate();
    }
  }

  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility != content::Visibility::VISIBLE) {
      Deactivate();
    }
  }

  const content::WeakDocumentPtr document_;
  base::CallbackListSubscription no_ai_;
  base::CallbackListSubscription deactivation_;
  base::CallbackListSubscription detachment_;
  base::CallbackListSubscription inactive_;
  scoped_refptr<ui::SelectFileDialog> dialog_;
  scoped_refptr<startup::CustodyLiveness> live_;
  std::optional<PairedChatPin> pin_;
  std::string session_;
  base::Uuid turn_;
  std::map<std::string, std::string> staged_;
  SettingsReply pick_reply_;
  bool sending_ = false;
  std::optional<std::string> pending_text_;
  base::ListValue pending_receipts_;
  std::optional<base::DictValue> verified_refusal_;
  base::WeakPtrFactory<PairedChatDraft> weak_factory_{this};

  DOCUMENT_USER_DATA_KEY_DECL();
};

DOCUMENT_USER_DATA_KEY_IMPL(PairedChatDraft);

class WorkspaceTurnUploadState
    : public content::DocumentUserData<WorkspaceTurnUploadState>,
      private ui::SelectFileDialog::Listener {
 public:
  ~WorkspaceTurnUploadState() override {
    CloseDialog();
    for (auto& [handle, stage] : stages_) {
      CancelWorkspaceUpload(std::move(stage));
    }
    if (reply_) {
      --Pending().normal;
    }
  }

  void Pick(content::RenderFrameHost& frame,
            BrowserWindowInterface& window,
            scoped_refptr<startup::WorkspaceWindowSession> session,
            std::string session_id,
            std::string turn_id,
            SettingsReply reply) {
    PruneExpired();
    if (dialog_ || reply_ || queue_in_flight_ ||
        Pending().normal >= kMaxPendingOperations ||
        !frame.ConsumeTransientUserActivation()) {
      std::move(reply).Run(WorkspaceRequestUnavailable());
      return;
    }
    if ((!session_id_.empty() && session_id_ != session_id) ||
        (!turn_id_.empty() && turn_id_ != turn_id)) {
      for (auto& [handle, stage] : stages_) {
        CancelWorkspaceUpload(std::move(stage));
      }
      stages_.clear();
    }
    session_ = std::move(session);
    session_id_ = std::move(session_id);
    turn_id_ = std::move(turn_id);
    owner_ = window.GetWeakPtr();
    document_ = frame.GetWeakDocumentPtr();
    auto* contents = content::WebContents::FromRenderFrameHost(&frame);
    no_ai_ = magican::GetNoAiCancellation(contents);
    reply_ = std::move(reply);
    ++Pending().normal;
    auto weak = weak_factory_.GetWeakPtr();
    const std::string path =
        base::StrCat({"/api/magician/v2/chat/sessions/", session_id_});
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            base::BindOnce(
                [](scoped_refptr<startup::WorkspaceWindowSession> session,
                   std::string session_id, std::string path) {
                  if (!session->current()) {
                    return false;
                  }
                  auto response = session->Request("GET", path, {});
                  if (!response || response->status != 200 ||
                      response->body.size() > 512 * 1024) {
                    return false;
                  }
                  auto body = base::JSONReader::ReadDict(response->body,
                                                         base::JSON_PARSE_RFC);
                  const auto* row = body ? body->FindDict("session") : nullptr;
                  const auto* id = row ? row->FindString("id") : nullptr;
                  const auto* status =
                      row ? row->FindString("status") : nullptr;
                  return id && *id == session_id && status &&
                         *status == "active" && session->current();
                },
                session_, session_id_, path),
            base::BindOnce(
                [](base::WeakPtr<WorkspaceTurnUploadState> state,
                   bool writable) {
                  if (state) {
                    state->OnConversationVerified(writable);
                  }
                },
                weak))) {
      FinishPick(WorkspaceRequestUnavailable());
    }
  }

  void OnConversationVerified(bool writable) {
    content::RenderFrameHost* frame = nullptr;
    if (!writable || !Current(&frame)) {
      FinishPick(WorkspaceRequestUnavailable());
      return;
    }
    auto dialog = ui::SelectFileDialog::Create(this, nullptr);
    if (!dialog) {
      FinishPick(WorkspaceRequestUnavailable());
      return;
    }
    dialog_ = dialog;
    ui::SelectFileDialog::FileTypeInfo types;
    auto* contents = content::WebContents::FromRenderFrameHost(frame);
    dialog->SelectFile(ui::SelectFileDialog::SELECT_OPEN_FILE, u"",
                       base::FilePath(), &types, 0, "",
                       contents->GetTopLevelNativeWindow());
  }

  void Queue(content::RenderFrameHost& frame,
             std::string turn_id,
             std::string text,
             const base::ListValue& handles,
             SettingsReply reply) {
    PruneExpired();
    const auto turn = base::Uuid::ParseLowercase(turn_id);
    if (!Current() || queue_in_flight_ || !turn.is_valid() || text.empty() ||
        text.size() > 4096 || handles.empty() || handles.size() > 3 ||
        Pending().normal >= kMaxPendingOperations ||
        !frame.ConsumeTransientUserActivation()) {
      std::move(reply).Run(WorkspaceRequestUnavailable());
      return;
    }
    base::ListValue receipts;
    std::vector<std::string> selected_handles;
    std::set<std::string> unique_handles;
    for (const auto& value : handles) {
      const auto* handle = value.GetIfString();
      const auto it = handle ? stages_.find(*handle) : stages_.end();
      if (!handle || !base::Uuid::ParseLowercase(*handle).is_valid() ||
          !unique_handles.insert(*handle).second || it == stages_.end() ||
          it->second.session != session_ ||
          it->second.session_id != session_id_ ||
          it->second.turn_id != turn_id ||
          it->second.expiry <= base::Time::Now()) {
        std::move(reply).Run(WorkspaceRequestUnavailable());
        return;
      }
      receipts.Append(it->second.receipt);
      selected_handles.push_back(*handle);
    }
    auto body =
        base::WriteJson(base::DictValue()
                            .Set("text", text)
                            .Set("chat_turn_id", turn_id)
                            .Set("attachment_receipts", std::move(receipts)));
    const std::string path = base::StrCat(
        {"/api/magician/v2/chat/sessions/", session_id_, "/bound-queue"});
    if (!body || body->size() > 24576) {
      std::move(reply).Run(WorkspaceRequestUnavailable());
      return;
    }
    ++Pending().normal;
    queue_in_flight_ = true;
    auto replies = base::SplitOnceCallback(std::move(reply));
    auto weak = weak_factory_.GetWeakPtr();
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            base::BindOnce(
                [](scoped_refptr<startup::WorkspaceWindowSession> session,
                   std::string path, std::string body) {
                  if (!session->current()) {
                    return std::optional<credential::InboundHttp>();
                  }
                  return session->Request("POST", path, std::move(body));
                },
                session_, path, std::move(*body)),
            base::BindOnce(
                [](base::WeakPtr<WorkspaceTurnUploadState> state,
                   std::vector<std::string> handles, SettingsReply reply,
                   std::optional<credential::InboundHttp> response) {
                  if (!state) {
                    Finish(false, std::move(reply),
                           WorkspaceAuthorityChanged());
                    return;
                  }
                  state->queue_in_flight_ = false;
                  if (!state->Current()) {
                    Finish(false, std::move(reply),
                           WorkspaceAuthorityChanged());
                    return;
                  }
                  if (!response || response->body.size() > 24576 ||
                      (response->status != 200 && response->status != 201)) {
                    Finish(false, std::move(reply),
                           WorkspaceRequestUnavailable());
                    return;
                  }
                  auto body = base::JSONReader::ReadDict(response->body,
                                                         base::JSON_PARSE_RFC);
                  if (!body) {
                    Finish(false, std::move(reply),
                           WorkspaceRequestUnavailable());
                    return;
                  }
                  for (const auto& handle : handles) {
                    const auto it = state->stages_.find(handle);
                    if (it != state->stages_.end()) {
                      state->stages_.erase(it);
                    }
                  }
                  Finish(false, std::move(reply),
                         base::DictValue()
                             .Set("ok", true)
                             .Set("status", response->status)
                             .Set("body", std::move(response->body)));
                },
                weak, std::move(selected_handles), std::move(replies.first)))) {
      queue_in_flight_ = false;
      Finish(false, std::move(replies.second), WorkspaceRequestUnavailable());
    }
  }

 private:
  friend class content::DocumentUserData<WorkspaceTurnUploadState>;
  explicit WorkspaceTurnUploadState(content::RenderFrameHost* frame)
      : DocumentUserData(frame) {}

  void PruneExpired() {
    for (auto it = stages_.begin(); it != stages_.end();) {
      if (it->second.expiry > base::Time::Now()) {
        ++it;
        continue;
      }
      CancelWorkspaceUpload(std::move(it->second));
      it = stages_.erase(it);
    }
  }

  bool Current(content::RenderFrameHost** frame_out = nullptr) const {
    auto* frame = document_.AsRenderFrameHostIfValid();
    auto* window = frame ? ReadyPackagedWorkspaceWindow(*frame) : nullptr;
    auto* contents =
        frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
    auto* tab =
        contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
    if (!frame || !window || window != owner_.get() ||
        startup::WorkspaceSessionForWindow(*window) != session_ || !session_ ||
        !session_->current() || !contents || !tab || !tab->IsActivated() ||
        contents->GetVisibility() != content::Visibility::VISIBLE ||
        !window->GetWindow() || !window->GetWindow()->IsActive() || !no_ai_ ||
        no_ai_->data.IsSet() || magican::NoAiTab(contents) ||
        WorkspaceChatSessionId(*frame) != session_id_) {
      return false;
    }
    if (frame_out) {
      *frame_out = frame;
    }
    return true;
  }

  void FileSelected(const ui::SelectedFileInfo& file, int index) override {
    if (index != 0 || !Current() || stages_.size() >= 3) {
      FinishPick(WorkspaceRequestUnavailable());
      return;
    }
    const base::FilePath path = file.path();
    CloseDialog();
    auto weak = weak_factory_.GetWeakPtr();
    auto session = session_;
    const std::string session_id = session_id_;
    const std::string turn_id = turn_id_;
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            base::BindOnce(&UploadWorkspaceFile, std::move(session), session_id,
                           turn_id, path),
            base::BindOnce(&WorkspaceTurnUploadState::OnUploaded, weak))) {
      FinishPick(WorkspaceRequestUnavailable());
    }
  }

  void MultiFilesSelected(
      const std::vector<ui::SelectedFileInfo>& files) override {
    if (files.size() == 1) {
      FileSelected(files.front(), 0);
    } else {
      FinishPick(WorkspaceRequestUnavailable());
    }
  }

  void FileSelectionCanceled() override {
    FinishPick(base::DictValue().Set("ok", true).Set("cancelled", true));
  }

  void OnUploaded(std::optional<WorkspaceUploadStage> stage) {
    if (!stage || !Current() || stages_.size() >= 3) {
      if (stage) {
        CancelWorkspaceUpload(std::move(*stage));
      }
      FinishPick(WorkspaceRequestUnavailable());
      return;
    }
    const std::string handle =
        base::Uuid::GenerateRandomV4().AsLowercaseString();
    const std::string display_name = stage->display_name;
    const std::string media_type = stage->media_type;
    const int byte_count = stage->byte_count;
    stages_.emplace(handle, std::move(*stage));
    FinishPick(base::DictValue()
                   .Set("ok", true)
                   .Set("handle", handle)
                   .Set("display_name", display_name)
                   .Set("media_type", media_type)
                   .Set("byte_count", byte_count));
  }

  void CloseDialog() {
    if (dialog_) {
      dialog_->ListenerDestroyed();
      dialog_.reset();
    }
  }

  void FinishPick(base::DictValue result) {
    CloseDialog();
    if (reply_) {
      Finish(false, std::move(reply_), std::move(result));
    }
  }

  DOCUMENT_USER_DATA_KEY_DECL();
  scoped_refptr<ui::SelectFileDialog> dialog_;
  content::WeakDocumentPtr document_;
  base::WeakPtr<BrowserWindowInterface> owner_;
  scoped_refptr<startup::WorkspaceWindowSession> session_;
  scoped_refptr<magican::NoAiCancellation> no_ai_;
  std::string session_id_;
  std::string turn_id_;
  SettingsReply reply_;
  std::map<std::string, WorkspaceUploadStage> stages_;
  bool queue_in_flight_ = false;
  base::WeakPtrFactory<WorkspaceTurnUploadState> weak_factory_{this};
};

DOCUMENT_USER_DATA_KEY_IMPL(WorkspaceTurnUploadState);

bool IsWorkspaceShellCursor(std::string_view cursor) {
  return cursor.size() <= 512 && std::ranges::all_of(cursor, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_';
         });
}

std::optional<base::DictValue> ParseWorkspaceShellReply(
    std::string_view text,
    const startup::WorkspaceWindowSession& session) {
  if (text.size() > 8 * 1024) {
    return std::nullopt;
  }
  auto body = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  const auto* generation =
      body ? body->FindString("workspace_generation") : nullptr;
  const auto* status = body ? body->FindString("status") : nullptr;
  const auto* cursor = body ? body->FindString("cursor") : nullptr;
  const auto* events = body ? body->FindList("events") : nullptr;
  if (!body || body->size() != 4 || !generation ||
      *generation != session.workspace().generation || !status ||
      (*status != "ready" && *status != "reset" && *status != "idle") ||
      !cursor || cursor->empty() || !IsWorkspaceShellCursor(*cursor) ||
      !events || events->size() > 32 ||
      (*status == "reset" && !events->empty())) {
    return std::nullopt;
  }
  for (const auto& event : *events) {
    const auto* dict = event.GetIfDict();
    const auto* kind = dict ? dict->FindString("kind") : nullptr;
    if (!dict || dict->size() != 1 || !kind ||
        (*kind != "feed_changed" && *kind != "work_changed" &&
         *kind != "conversations_changed" &&
         *kind != "workspace_metadata_changed")) {
      return std::nullopt;
    }
  }
  return body;
}

// One credit per document request and one socket per Workspace child.
std::set<base::UnguessableToken>& WorkspaceShellSockets() {
  static base::NoDestructor<std::set<base::UnguessableToken>> sockets;
  return *sockets;
}

class WorkspaceShellSubscription final
    : public content::DocumentUserData<WorkspaceShellSubscription>,
      public content::WebContentsObserver {
 public:
  void Read(const base::DictValue& args, SettingsReply reply) {
    const auto* cursor = args.FindString("cursor");
    const std::string requested = cursor ? *cursor : std::string();
    if (args.size() != (cursor ? 1u : 0u) ||
        !IsWorkspaceShellCursor(requested) || reply_) {
      std::move(reply).Run(WorkspaceRequestUnavailable());
      return;
    }
    if (requested != last_cursor_) {
      Retire();
      std::move(reply).Run(WorkspaceAuthorityChanged());
      return;
    }
    auto* frame = document_.AsRenderFrameHostIfValid();
    auto* window = frame ? ReadyPackagedWorkspaceWindow(*frame) : nullptr;
    auto* contents = web_contents();
    auto* tab =
        contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
    if (!window || !tab || !tab->IsActivated() ||
        contents->GetVisibility() != content::Visibility::VISIBLE ||
        magican::NoAiTab(contents)) {
      Retire();
      std::move(reply).Run(WorkspaceAuthorityChanged());
      return;
    }
    if (session_ && !Current()) {
      Retire();
      std::move(reply).Run(WorkspaceAuthorityChanged());
      return;
    }
    const bool first_frame = !socket_;
    if (first_frame) {
      auto session = startup::WorkspaceSessionForWindow(*window);
      const auto key = WorkspaceDocumentKey(*frame);
      if (!session || !key ||
          WorkspaceShellSockets().size() >= kMaxPendingOperations ||
          !WorkspaceShellSockets().insert(*key).second) {
        std::move(reply).Run(WorkspaceRequestUnavailable());
        return;
      }
      socket_key_ = *key;
      socket_reserved_ = true;
      owner_ = window->GetWeakPtr();
      session_ = std::move(session);
      socket_ = session_->OpenShellSocket(requested);
      if (!socket_) {
        Retire();
        std::move(reply).Run(WorkspaceRequestUnavailable());
        return;
      }
      deactivation_ = tab->RegisterWillDeactivate(
          base::BindRepeating([](WorkspaceShellSubscription* self,
                                 tabs::TabInterface*) { self->Retire(); },
                              base::Unretained(this)));
      detachment_ = tab->RegisterWillDetach(base::BindRepeating(
          [](WorkspaceShellSubscription* self, tabs::TabInterface*,
             tabs::TabInterface::DetachReason) { self->Retire(); },
          base::Unretained(this)));
    }
    std::string ack;
    if (!first_frame) {
      auto json = base::WriteJson(base::DictValue().Set("cursor", requested));
      if (!json) {
        Retire();
        std::move(reply).Run(WorkspaceRequestUnavailable());
        return;
      }
      ack = std::move(*json);
    }
    reply_ = std::move(reply);
    socket_->Read(std::move(ack),
                  base::BindOnce(&WorkspaceShellSubscription::OnMessage,
                                 weak_factory_.GetWeakPtr()));
  }

  void Retire() {
    last_cursor_.clear();
    CloseSocket();
    if (reply_) {
      std::move(reply_).Run(WorkspaceAuthorityChanged());
    }
  }

 private:
  friend class content::DocumentUserData<WorkspaceShellSubscription>;
  explicit WorkspaceShellSubscription(content::RenderFrameHost* frame)
      : DocumentUserData(frame),
        WebContentsObserver(content::WebContents::FromRenderFrameHost(frame)),
        document_(frame->GetWeakDocumentPtr()),
        no_ai_(magican::ObserveNoAiTabChanges(base::BindRepeating(
            [](WorkspaceShellSubscription* self,
               base::WeakPtr<content::WebContents> contents) {
              if (contents && contents.get() == self->web_contents() &&
                  magican::NoAiTab(contents.get())) {
                self->Retire();
              }
            },
            base::Unretained(this)))) {}

  ~WorkspaceShellSubscription() override { Retire(); }

  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility != content::Visibility::VISIBLE) {
      Retire();
    }
  }

  void DidStartNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame() && !navigation->IsSameDocument()) {
      Retire();
    }
  }

  bool Current() const {
    auto* frame = document_.AsRenderFrameHostIfValid();
    auto* window = frame ? ReadyPackagedWorkspaceWindow(*frame) : nullptr;
    auto* contents = web_contents();
    auto* tab =
        contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
    return window && window == owner_.get() && session_ &&
           session_->current() && WorkspaceDocumentKey(*frame) == socket_key_ &&
           startup::WorkspaceSessionForWindow(*window) == session_ && tab &&
           tab->IsActivated() &&
           contents->GetVisibility() == content::Visibility::VISIBLE &&
           !magican::NoAiTab(contents);
  }

  void OnMessage(std::optional<std::string> text) {
    if (!Current()) {
      Retire();
      return;
    }
    auto message =
        text ? ParseWorkspaceShellReply(*text, *session_) : std::nullopt;
    if (!message) {
      // Only a reconnect in the same live document may resume last_cursor_.
      // Keeping the window/session proof prevents a different child from
      // borrowing it after a connection failure.
      CloseTransport();
      std::move(reply_).Run(WorkspaceRequestUnavailable());
      return;
    }
    last_cursor_ = *message->FindString("cursor");
    message->Set("ok", true);
    std::move(reply_).Run(std::move(*message));
  }

  void CloseTransport() {
    weak_factory_.InvalidateWeakPtrs();
    socket_.reset();
    if (std::exchange(socket_reserved_, false)) {
      WorkspaceShellSockets().erase(*socket_key_);
    }
  }

  void CloseSocket() {
    CloseTransport();
    socket_key_.reset();
    owner_.reset();
    session_.reset();
    deactivation_ = {};
    detachment_ = {};
  }

  DOCUMENT_USER_DATA_KEY_DECL();
  const content::WeakDocumentPtr document_;
  const base::CallbackListSubscription no_ai_;
  base::CallbackListSubscription deactivation_;
  base::CallbackListSubscription detachment_;
  base::WeakPtr<BrowserWindowInterface> owner_;
  scoped_refptr<startup::WorkspaceWindowSession> session_;
  std::optional<base::UnguessableToken> socket_key_;
  bool socket_reserved_ = false;
  std::unique_ptr<startup::WorkspaceShellSocket> socket_;
  std::string last_cursor_;
  SettingsReply reply_;
  base::WeakPtrFactory<WorkspaceShellSubscription> weak_factory_{this};
};

DOCUMENT_USER_DATA_KEY_IMPL(WorkspaceShellSubscription);

void ReadWorkspaceShellUpdates(content::RenderFrameHost& frame,
                               const base::DictValue& args,
                               SettingsReply reply) {
  auto* subscription =
      WorkspaceShellSubscription::GetOrCreateForCurrentDocument(&frame);
  subscription->Read(args, std::move(reply));
}

// Only the packaged Settings document may edit its own workspace metadata.
// Other workspace mutations stay with their dedicated native commands.
bool IsWorkspaceMetadataEdit(content::RenderFrameHost& frame,
                             const startup::WorkspaceRow& workspace,
                             std::string_view path,
                             std::string_view body) {
  const auto document_path = frame.GetLastCommittedURL().path();
  if ((document_path != "/settings" && document_path != "/settings/") ||
      path != base::StrCat({"/api/magician/v2/workspaces/", workspace.id}) ||
      body.size() > 4096 || workspace.generation.empty()) {
    return false;
  }
  const auto metadata = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  const auto* generation =
      metadata ? metadata->FindString("expected_generation") : nullptr;
  return generation && *generation == workspace.generation &&
         std::ranges::all_of(*metadata, [](const auto& entry) {
           return entry.first == "display_name" ||
                  entry.first == "description" || entry.first == "color_rgb" ||
                  entry.first == "expected_generation";
         });
}

// A bound transcript can enqueue text in the exact conversation displayed by
// its packaged document. No channel, workspace override or tool arguments
// can be supplied through this native path.
bool IsWorkspaceChatSend(content::RenderFrameHost& frame,
                         std::string_view path,
                         std::string_view body) {
  const GURL& document = frame.GetLastCommittedURL();
  const auto document_path = document.path();
  if (document_path != "/chat" && document_path != "/chat/" &&
      !(document_path.starts_with("/t/") &&
        (document_path.ends_with("/chat") || document_path.ends_with("/chat/")))) {
    return false;
  }
  std::optional<std::string> session;
  bool has_drop = false;
  for (net::QueryIterator it(document); !it.IsAtEnd(); it.Advance()) {
    if (it.GetKey() == "session" && !session) {
      session = it.GetUnescapedValue();
    } else if (it.GetKey() == "drop" && !has_drop) {
      has_drop = true;
    } else {
      return false;
    }
  }
  if (!session || session->empty() || session->size() > 256 || session->front() == '.' ||
      !std::ranges::all_of(*session, [](char ch) {
        return base::IsAsciiAlphaNumeric(ch) || ch == '-' || ch == '_' ||
               ch == '.';
      }) ||
      path != base::StrCat(
                  {"/api/magician/v2/chat/sessions/", *session, "/bound-queue"}) ||
      body.size() > 24576) {
    return false;
  }
  const auto payload = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  const auto* text = payload ? payload->FindString("text") : nullptr;
  const auto* turn = payload ? payload->FindString("chat_turn_id") : nullptr;
  return payload && payload->size() == 2 && text && !text->empty() &&
         text->size() <= 4096 && turn &&
         base::Uuid::ParseLowercase(*turn).is_valid();
}

// Retire a pending mutation when its source tab or document changes, even
// when a tab move or app-router navigation preserves the RenderFrameHost.
// A payment prompt may move native focus while the source stays selected.
class WorkspaceMutationSourceTab : public content::WebContentsObserver,
                                   public ProfileAttributesStorage::Observer {
 public:
  WorkspaceMutationSourceTab(content::WebContents& contents,
                             tabs::TabInterface& tab)
      : content::WebContentsObserver(&contents),
        deactivation_(tab.RegisterWillDeactivate(
            base::BindRepeating([](WorkspaceMutationSourceTab* source,
                                   tabs::TabInterface*) { source->Retire(); },
                                base::Unretained(this)))),
        detachment_(tab.RegisterWillDetach(base::BindRepeating(
            [](WorkspaceMutationSourceTab* source,
               tabs::TabInterface*,
               tabs::TabInterface::DetachReason) { source->Retire(); },
            base::Unretained(this)))) {}

  ~WorkspaceMutationSourceTab() override { Retire(); }

  void WatchPersonalProfile(Profile& profile) {
    personal_path_ = profile.GetPath();
    prefs_.Init(g_browser_process->local_state());
    const auto retire = base::BindRepeating(&WorkspaceMutationSourceTab::Retire,
                                            base::Unretained(this));
    prefs_.Add(prefs::kMagicanWorkspaceProfiles, retire);
    prefs_.Add(prefs::kMagicanLegacyWorkspaceImports, retire);
    attributes_.Observe(
        &g_browser_process->profile_manager()->GetProfileAttributesStorage());
  }

  base::WeakPtr<WorkspaceMutationSourceTab> GetWeakPtr() {
    return weak_factory_.GetWeakPtr();
  }

  void SetReviewWidget(base::WeakPtr<views::Widget> widget) {
    review_widget_ = std::move(widget);
  }

  const scoped_refptr<startup::CustodyLiveness> live =
      base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);

 private:
  void Retire() {
    live->data.store(false);
    if (review_widget_ && !review_widget_->IsClosed()) {
      review_widget_->Close();
    }
  }

  void DidStartNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame()) {
      Retire();
    }
  }

  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame() && navigation->HasCommitted()) {
      Retire();
    }
  }

  void WebContentsDestroyed() override {
    Retire();
    attributes_.Reset();
    prefs_.Reset();
  }

  void OnProfileWillBeRemoved(const base::FilePath& path) override {
    if (path == personal_path_) {
      Retire();
    }
  }

  void OnProfileSigninRequiredChanged(const base::FilePath& path) override {
    OnProfileWillBeRemoved(path);
  }

  void OnProfileIsOmittedChanged(const base::FilePath& path) override {
    OnProfileWillBeRemoved(path);
  }

  base::CallbackListSubscription deactivation_;
  base::CallbackListSubscription detachment_;
  base::FilePath personal_path_;
  PrefChangeRegistrar prefs_;
  base::ScopedObservation<ProfileAttributesStorage,
                          ProfileAttributesStorage::Observer>
      attributes_{this};
  base::WeakPtr<views::Widget> review_widget_;
  base::WeakPtrFactory<WorkspaceMutationSourceTab> weak_factory_{this};
};

struct SpendReviewAnswer {
  base::WaitableEvent done;
  bool accepted = false;
};

void ShowMacPaymentReview(
    base::WeakPtr<WorkspaceMutationSourceTab> source,
    base::WeakPtr<BrowserWindowInterface> window,
    scoped_refptr<base::RefCountedData<SpendReviewAnswer>> answer,
    base::TimeTicks deadline,
    std::string amount,
    std::string payee,
    bool read_from_page) {
  if (!source || !source->live->data.load() || !window || !window->IsActive() ||
      window->IsDeleteScheduled() || base::TimeTicks::Now() >= deadline) {
    answer->data.done.Signal();
    return;
  }
  ui::DialogModel::Builder builder;
  builder.SetTitle(u"Confirm this payment")
      .AddParagraph(
          ui::DialogModelLabel(u"Amount  " + base::UTF8ToUTF16(amount)))
      .AddParagraph(
          ui::DialogModelLabel(u"Payee  " + base::UTF8ToUTF16(payee)));
  if (read_from_page) {
    builder.AddParagraph(ui::DialogModelLabel(
        u"Read from this page. No payment provider verified these terms."));
  }
  auto dialog =
      builder
          .AddParagraph(ui::DialogModelLabel(
              u"Use Touch ID or your Mac password to authorize this payment."))
          .AddOkButton(
              base::BindOnce(
                  [](base::WeakPtr<WorkspaceMutationSourceTab> source,
                     scoped_refptr<base::RefCountedData<SpendReviewAnswer>>
                         answer,
                     base::TimeTicks deadline) {
                    answer->data.accepted = source &&
                                            source->live->data.load() &&
                                            base::TimeTicks::Now() < deadline;
                  },
                  source, answer, deadline),
              ui::DialogModel::Button::Params().SetLabel(u"Continue"))
          .AddCancelButton(base::DoNothing())
          .OverrideDefaultButton(ui::mojom::DialogButton::kCancel)
          .SetEnableInputProtection(true)
          .SetDialogDestroyingCallback(base::BindOnce(
              [](scoped_refptr<base::RefCountedData<SpendReviewAnswer>>
                     answer) { answer->data.done.Signal(); },
              answer))
          .Build();
  auto* widget = chrome::ShowBrowserModal(window.get(), std::move(dialog));
  if (widget && source && source->live->data.load()) {
    auto weak_widget = widget->GetWeakPtr();
    source->SetReviewWidget(weak_widget);
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(
            [](base::WeakPtr<views::Widget> widget) {
              if (widget && !widget->IsClosed()) {
                widget->Close();
              }
            },
            std::move(weak_widget)),
        std::max(deadline - base::TimeTicks::Now(), base::TimeDelta()));
  } else if (widget) {
    widget->Close();
  }
}

struct PersonalSpendGrant {
  startup::CustodyOwner owner;
  startup::CustodyTicket ticket;
  startup::Scope scope;
  startup::BearerTag tag;
  uint64_t route_revision;
};

std::optional<PersonalSpendGrant> ReadPersonalSpendGrant(Profile& profile) {
  auto scope = PersonalSyncScope(profile);
  const auto tag = startup::GetStartupSession().VerifiedSessionBearerTag(
      reinterpret_cast<uintptr_t>(&profile));
  if (!scope || !tag) {
    return std::nullopt;
  }
  const auto* attributes = g_browser_process->profile_manager()
                               ->GetProfileAttributesStorage()
                               .GetProfileAttributesWithPath(profile.GetPath());
  if (!attributes || attributes->IsOmitted()) {
    return std::nullopt;
  }
  auto owner = startup::MakeCustodyOwner(profile.GetPath());
  auto ticket = startup::ObserveCustody(owner);
  return PersonalSpendGrant{std::move(owner), std::move(ticket),
                            std::move(*scope), *tag,
                            settings::EngineRouteRevision()};
}

struct PairedApprovalAuthority {
  base::WeakPtr<BrowserWindowInterface> window;
  scoped_refptr<startup::WorkspaceWindowSession> session;
  std::optional<PersonalSpendGrant> personal;
  GURL engine;
  uint64_t endpoint_generation;

  bool Matches(const PairedApprovalAuthority& other) const {
    return window && window.get() == other.window.get() &&
           engine == other.engine &&
           endpoint_generation == other.endpoint_generation &&
           session == other.session &&
           (session
                ? session->current()
                : personal && other.personal && personal->ticket.current() &&
                      personal->scope == other.personal->scope &&
                      personal->tag == other.personal->tag &&
                      personal->route_revision ==
                          other.personal->route_revision);
  }
};

std::optional<PairedApprovalAuthority> PairedApprovalOwner(
    content::RenderFrameHost& frame) {
  const auto& url = frame.GetLastCommittedURL();
  if (!IsActiveRegularPrimaryFrame(frame) || !frame.GetWebUI() ||
      !IsLocalSettingsUrl(url) || url.path() != "/sync" || url.has_ref() ||
      !base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces)) {
    return std::nullopt;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* collection = GlobalBrowserCollection::GetInstance();
  auto* window =
      collection ? collection->FindBrowserWithTab(contents) : nullptr;
  auto endpoint = sync::GetLocalSyncEndpoint();
  if (!window || !window->GetTabStripModel() || !window->IsActive() ||
      window->IsDeleteScheduled() ||
      window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      window->GetTabStripModel()->GetActiveWebContents() != contents ||
      contents->GetController().GetPendingEntry() ||
      window->GetProfile()->ShutdownStarted() ||
      window->GetProfile()->IsEnterpriseIsolatedModeProfile() || !endpoint) {
    return std::nullopt;
  }
  const bool bound = startup::RequiresWorkspaceWindowSession(*window);
  auto session = bound ? startup::WorkspaceSessionForWindow(*window) : nullptr;
  auto personal =
      bound ? std::nullopt : ReadPersonalSpendGrant(*window->GetProfile());
  if ((!session && !personal) ||
      (session && (!session->current() ||
                   !url::Origin::Create(endpoint->origin)
                        .IsSameOriginWith(session->roster().engine)))) {
    return std::nullopt;
  }
  return PairedApprovalAuthority{
      window->GetWeakPtr(), std::move(session), std::move(personal),
      std::move(endpoint->origin), sync::GetLocalSyncEndpointGeneration()};
}

class PairedApprovalDocument
    : public content::DocumentUserData<PairedApprovalDocument> {
 public:
  ~PairedApprovalDocument() override = default;

  bool in_flight = false;
  std::optional<PairedApprovalAuthority> listed_authority;
  std::unique_ptr<WorkspaceMutationSourceTab> listed_source;
  base::DictValue listed;
  base::TimeTicks listed_until;

 private:
  friend class content::DocumentUserData<PairedApprovalDocument>;
  explicit PairedApprovalDocument(content::RenderFrameHost* frame)
      : DocumentUserData(frame) {}

  DOCUMENT_USER_DATA_KEY_DECL();
};

DOCUMENT_USER_DATA_KEY_IMPL(PairedApprovalDocument);

std::optional<base::DictValue> ReadPairedApprovalRows(
    const base::ListValue& rows) {
  if (rows.size() > 256) {
    return std::nullopt;
  }
  base::DictValue indexed;
  for (const auto& item : rows) {
    const auto* row = item.GetIfDict();
    const auto* id = row ? row->FindString("request_id") : nullptr;
    const auto* code = row ? row->FindString("comparison_code") : nullptr;
    const auto* device = row ? row->FindString("device_label") : nullptr;
    const auto* workspace = row ? row->FindString("workspace_label") : nullptr;
    const auto* state = row ? row->FindString("state") : nullptr;
    const auto chat_write = row ? row->FindBool("chat_write") : std::nullopt;
    if (!row || !id || !base::Uuid::ParseLowercase(*id).is_valid() ||
        indexed.contains(*id) || !code ||
        (row->contains("chat_write") && !chat_write.has_value()) ||
        *code != base::ToUpperASCII(std::string_view(*id).substr(0, 8)) ||
        !device || device->size() > 256 || !workspace ||
        workspace->size() > 1024 || !state ||
        (*state != "pending" && *state != "approved" && *state != "denied" &&
         *state != "revoked")) {
      return std::nullopt;
    }
    indexed.Set(*id, base::DictValue()
                         .Set("requestId", *id)
                         .Set("comparisonCode", *code)
                         .Set("deviceLabel", *device)
                         .Set("workspaceLabel", *workspace)
                         .Set("chatWrite", chat_write.value_or(false))
                         .Set("state", *state));
  }
  return indexed;
}

std::optional<base::DictValue> FetchPairedApproval(
    const PairedApprovalAuthority& authority,
    const startup::CustodyLiveness& source,
    const startup::CustodyLiveness& endpoint_live,
    std::string_view id,
    std::string_view decision) {
  const auto live = [&] {
    return source.data.load() && endpoint_live.data.load();
  };
  if (!live()) {
    return std::nullopt;
  }
  std::optional<credential::InboundHttp> reply;
  if (authority.session) {
    reply = authority.session->RequestPairedProductApproval(id, decision, live);
  } else if (authority.personal) {
    const auto& personal = *authority.personal;
    reply = startup::RequestPersonalPairedProductApproval(
        personal.owner, personal.ticket, personal.scope, personal.tag,
        personal.route_revision, authority.engine, id, decision, live);
  }
  if (!live() || !reply || reply->status != 200 ||
      reply->body.size() > 512 * 1024) {
    return std::nullopt;
  }
  auto parsed = base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  if (!parsed) {
    return std::nullopt;
  }
  if (id.empty()) {
    const auto* rows = parsed->FindList("requests");
    return rows ? ReadPairedApprovalRows(*rows) : std::nullopt;
  }
  const auto* returned_id = parsed->FindString("request_id");
  const auto* code = parsed->FindString("comparison_code");
  const auto* state = parsed->FindString("state");
  const bool approval =
      decision == "approve" || decision == "approve_chat_write";
  const auto expected = approval             ? "approved"
                        : decision == "deny" ? "denied"
                                             : "revoked";
  if (!returned_id || *returned_id != id || !code ||
      *code != base::ToUpperASCII(id.substr(0, 8)) || !state ||
      *state != expected) {
    return std::nullopt;
  }
  return base::DictValue().Set("state", *state);
}

void RunPairedOwnerApproval(content::RenderFrameHost& frame,
                            bool decide,
                            const base::DictValue& args,
                            SettingsReply reply) {
  auto authority = PairedApprovalOwner(frame);
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* tab =
      contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  if (!authority || !tab || Pending().normal >= kMaxPendingOperations) {
    std::move(reply).Run(
        SettingsUiError("Open Sync on the Mac that serves this Workspace."));
    return;
  }
  auto* page = PairedApprovalDocument::GetOrCreateForCurrentDocument(&frame);
  if (page->in_flight) {
    std::move(reply).Run(
        SettingsUiError("A request is already being checked."));
    return;
  }
  std::string id;
  std::string decision;
  if (decide) {
    const auto* picked = args.FindString("requestId");
    const auto* action = args.FindString("decision");
    const auto* typed = args.FindString("comparisonCode");
    const auto* row = picked ? page->listed.FindDict(*picked) : nullptr;
    const auto* state = row ? row->FindString("state") : nullptr;
    const auto* expected = row ? row->FindString("comparisonCode") : nullptr;
    const bool pending = state && *state == "pending";
    const bool requested_chat_write =
        row && row->FindBool("chatWrite").value_or(false);
    const bool approval =
        action &&
        *action == (requested_chat_write ? "approve_chat_write" : "approve");
    const bool permitted =
        action && expected &&
        ((approval && pending && typed && *typed == *expected) ||
         (*action == "deny" && pending && !typed) ||
         (*action == "revoke" && state && *state == "approved" && !typed));
    if (!picked || !permitted || args.size() != (approval ? 3u : 2u) ||
        !page->listed_authority ||
        !page->listed_authority->Matches(*authority) ||
        !page->listed_source || !page->listed_source->live->data.load() ||
        page->listed_until <= base::TimeTicks::Now() ||
        !frame.ConsumeTransientUserActivation()) {
      std::move(reply).Run(
          SettingsUiError("Refresh requests and review the comparison code."));
      return;
    }
    id = *picked;
    decision = *action;
  } else if (!args.empty()) {
    std::move(reply).Run(SettingsUiError("Invalid approval request."));
    return;
  }

  page->listed.clear();
  page->listed_authority.reset();
  page->listed_source.reset();
  page->in_flight = true;
  auto source = std::make_unique<WorkspaceMutationSourceTab>(*contents, *tab);
  if (authority->personal) {
    source->WatchPersonalProfile(*authority->window->GetProfile());
  }
  auto source_live = source->live;
  auto endpoint_live =
      base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);
  auto endpoint_change = sync::AddLocalSyncEndpointObserver(base::BindRepeating(
      [](scoped_refptr<startup::CustodyLiveness> live) {
        live->data.store(false);
      },
      endpoint_live));
  ++Pending().normal;
  auto [finish, unavailable] = base::SplitOnceCallback(std::move(reply));
  auto request = base::BindOnce(
      [](PairedApprovalAuthority authority,
         scoped_refptr<startup::CustodyLiveness> source_live,
         scoped_refptr<startup::CustodyLiveness> endpoint_live, std::string id,
         std::string decision) {
        return FetchPairedApproval(authority, *source_live, *endpoint_live, id,
                                   decision);
      },
      *authority, std::move(source_live), endpoint_live, std::move(id),
      std::move(decision));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
          std::move(request),
          base::BindOnce(
              [](content::WeakDocumentPtr document,
                 PairedApprovalAuthority admitted,
                 std::unique_ptr<WorkspaceMutationSourceTab> source,
                 base::CallbackListSubscription endpoint_change,
                 scoped_refptr<startup::CustodyLiveness> endpoint_live,
                 bool decide, SettingsReply reply,
                 std::optional<base::DictValue> result) {
                auto* frame = document.AsRenderFrameHostIfValid();
                auto* page =
                    frame ? PairedApprovalDocument::GetForCurrentDocument(frame)
                          : nullptr;
                if (page) {
                  page->in_flight = false;
                }
                auto authority =
                    page ? PairedApprovalOwner(*frame) : std::nullopt;
                if (!result || !authority || !admitted.Matches(*authority) ||
                    !source->live->data.load() || !endpoint_live->data.load()) {
                  Finish(false, std::move(reply),
                         SettingsUiError("Request status is unavailable. "
                                         "Refresh before making a decision."));
                  return;
                }
                if (decide) {
                  result->Set("ok", true);
                  Finish(false, std::move(reply), std::move(*result));
                  return;
                }
                base::ListValue rows;
                for (const auto item : *result) {
                  rows.Append(item.second.Clone());
                }
                page->listed = std::move(*result);
                page->listed_authority = std::move(authority);
                page->listed_source = std::move(source);
                page->listed_until = base::TimeTicks::Now() + base::Minutes(2);
                Finish(false, std::move(reply),
                       base::DictValue()
                           .Set("ok", true)
                           .Set("requests", std::move(rows)));
              },
              frame.GetWeakDocumentPtr(), std::move(*authority),
              std::move(source), std::move(endpoint_change),
              std::move(endpoint_live), decide, std::move(finish)))) {
    page->in_flight = false;
    Finish(false, std::move(unavailable),
           SettingsUiError("Request status is unavailable."));
  }
}

void ConfirmWorkspaceSpend(content::RenderFrameHost& frame,
                           const base::DictValue& args,
                           SettingsReply reply) {
  auto* window = PackagedAppTabWindow(frame);
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* tab =
      contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  const auto* approval = args.FindString("approval");
  const auto path = frame.GetLastCommittedURL().path();
  if (!window || window->IsDeleteScheduled() || !window->IsActive() ||
      window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      !BrowserInitState::From(window) || !window->GetTabStripModel() || !tab ||
      window->GetProfile()->IsEnterpriseIsolatedModeProfile() ||
      window->GetProfile()->ShutdownStarted() ||
      contents->GetController().GetPendingEntry() ||
      !base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces) ||
      window->GetTabStripModel()->GetActiveWebContents() != contents ||
      magican::NoAiTab(contents) ||
      (path != "/attention" && path != "/work" &&
       !chrome::IsMagicanFeedPath(frame.GetLastCommittedURL())) ||
      args.size() != 1 || !approval ||
      !base::Uuid::ParseLowercase(*approval).is_valid() ||
      Pending().authorization) {
    std::move(reply).Run(
        SettingsUiError("Select a spending approval to continue."));
    return;
  }

  const bool tagged = startup::RequiresWorkspaceWindowSession(*window);
  auto session = tagged ? startup::WorkspaceSessionForWindow(*window) : nullptr;
  auto personal =
      tagged ? std::nullopt : ReadPersonalSpendGrant(*window->GetProfile());
  if ((!session && !personal) || !frame.ConsumeTransientUserActivation()) {
    std::move(reply).Run(
        SettingsUiError("Select a spending approval to continue."));
    return;
  }

  auto live =
      PackagedLoginDocument::GetOrCreateForCurrentDocument(&frame)->live;
  auto source = std::make_unique<WorkspaceMutationSourceTab>(*contents, *tab);
  if (personal) {
    source->WatchPersonalProfile(*window->GetProfile());
  }
  auto tab_live = source->live;
  auto no_ai = magican::GetNoAiCancellation(contents);
  auto request_review = base::BindRepeating(
      [](scoped_refptr<base::SequencedTaskRunner> ui_runner,
         base::WeakPtr<WorkspaceMutationSourceTab> source,
         base::WeakPtr<BrowserWindowInterface> window,
         const std::string& amount, const std::string& payee,
         bool read_from_page) {
        constexpr auto kReviewTimeout = base::Seconds(45);
        auto answer =
            base::MakeRefCounted<base::RefCountedData<SpendReviewAnswer>>();
        return ui_runner->PostTask(
                   FROM_HERE,
                   base::BindOnce(&ShowMacPaymentReview, source, window, answer,
                                  base::TimeTicks::Now() + kReviewTimeout,
                                  amount, payee, read_from_page)) &&
               answer->data.done.TimedWait(kReviewTimeout) &&
               answer->data.accepted;
      },
      base::SequencedTaskRunner::GetCurrentDefault(), source->GetWeakPtr(),
      window->GetWeakPtr());
  auto [settled, unavailable] = base::SplitOnceCallback(std::move(reply));
  Pending().authorization = true;
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(
              [](scoped_refptr<startup::WorkspaceWindowSession> session,
                 std::optional<PersonalSpendGrant> personal,
                 scoped_refptr<startup::CustodyLiveness> live,
                 scoped_refptr<startup::CustodyLiveness> tab_live,
                 scoped_refptr<magican::NoAiCancellation> no_ai,
                 base::RepeatingCallback<bool(const std::string&,
                                              const std::string&, bool)>
                     request_review,
                 const std::string& approval) {
                const auto current = [&] {
                  return live->data.load() && tab_live->data.load() && no_ai &&
                         !no_ai->data.IsSet();
                };
                const auto confirm_review = [&](const std::string& amount,
                                                const std::string& payee,
                                                bool read_from_page) {
                  return current() &&
                         request_review.Run(amount, payee, read_from_page) &&
                         current();
                };
                if (session) {
                  return session->ConfirmSpendWithTouchId(approval, current,
                                                          confirm_review);
                }
                return personal ? startup::ConfirmPersonalSpendWithTouchId(
                                      personal->owner, personal->ticket,
                                      personal->scope, personal->tag,
                                      personal->route_revision, approval,
                                      current, confirm_review)
                                : startup::MacSpendOutcome::kRefused;
              },
              std::move(session), std::move(personal), std::move(live),
              std::move(tab_live), std::move(no_ai), std::move(request_review),
              *approval),
          base::BindOnce(
              [](std::unique_ptr<WorkspaceMutationSourceTab> source,
                 SettingsReply reply, startup::MacSpendOutcome outcome) {
                source.reset();
                switch (outcome) {
                  case startup::MacSpendOutcome::kCommitted:
                    Finish(true, std::move(reply),
                           base::DictValue().Set("ok", true));
                    return;
                  case startup::MacSpendOutcome::kUnconfirmed:
                    Finish(true, std::move(reply),
                           SettingsUiError(
                               "The confirmation is unverified. Check the "
                               "original run before trying again."));
                    return;
                  case startup::MacSpendOutcome::kRefused:
                    Finish(true, std::move(reply),
                           SettingsUiError(
                               "This spending approval was not confirmed."));
                    return;
                }
              },
              std::move(source), std::move(settled)))) {
    Finish(true, std::move(unavailable),
           SettingsUiError("Mac payment confirmation is unavailable."));
  }
}

bool IsWorkspaceRunSelector(const std::string* id) {
  return id && !id->empty() && id->size() <= 160 &&
         std::ranges::all_of(*id, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_';
         });
}

enum class WorkspaceFeedAction { kStop, kKeep };

bool ScopedFeedRunAllows(const startup::WorkspaceWindowSession& session,
                         std::string_view path,
                         std::string_view task,
                         std::string_view execution,
                         WorkspaceFeedAction action) {
  const auto response =
      session.Request("GET", base::StrCat({path, "/execution-panel"}), {});
  if (!response || response->status != 200 ||
      response->body.size() > 512 * 1024) {
    return false;
  }
  const auto panel =
      base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
  const auto* overview = panel ? panel->FindDict("overview") : nullptr;
  const auto* debug = panel ? panel->FindDict("debug") : nullptr;
  const auto* selected =
      debug ? debug->FindDict("selected_execution") : nullptr;
  const auto matches = [](const base::DictValue* row, std::string_view field,
                          std::string_view expected) {
    const auto* value = row ? row->FindString(field) : nullptr;
    return value && *value == expected;
  };
  return matches(overview, "principal",
                 session.roster().login_scope.principal) &&
         matches(overview, "workspace", session.workspace().id) &&
         matches(overview, "task_id", task) &&
         matches(overview, "execution_id", execution) &&
         matches(selected, "execution_id", execution) &&
         (action == WorkspaceFeedAction::kKeep
              ? matches(selected, "status", "completed")
              : matches(selected, "status", "running") ||
                    matches(selected, "status", "paused"));
}

void ApplyWorkspaceFeedAction(
    content::RenderFrameHost& frame,
    BrowserWindowInterface& window,
    scoped_refptr<startup::WorkspaceWindowSession> session,
    const base::DictValue& args,
    WorkspaceFeedAction action,
    SettingsReply reply) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* tab =
      contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  const auto* task = args.FindString("taskId");
  const auto* execution = args.FindString("executionId");
  const auto feed_path = frame.GetLastCommittedURL().path();
  if (!session || !tab || !tab->IsActivated() || !window.IsActive() ||
      window.GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      magican::NoAiTab(contents) ||
      (feed_path != "/feed" && feed_path != "/feed/") || args.size() != 2 ||
      !IsWorkspaceRunSelector(task) || !IsWorkspaceRunSelector(execution) ||
      Pending().normal >= kMaxPendingOperations ||
      !frame.ConsumeTransientUserActivation()) {
    std::move(reply).Run(WorkspaceRequestUnavailable());
    return;
  }
  auto source = std::make_unique<WorkspaceMutationSourceTab>(*contents, *tab);
  auto tab_live = source->live;
  auto no_ai = magican::GetNoAiCancellation(contents);
  ++Pending().normal;
  auto [done, refused] = base::SplitOnceCallback(std::move(reply));
  auto task_on_worker = base::BindOnce(
      [](scoped_refptr<startup::WorkspaceWindowSession> session,
         scoped_refptr<startup::CustodyLiveness> live,
         scoped_refptr<magican::NoAiCancellation> no_ai, std::string task,
         std::string execution, WorkspaceFeedAction action) {
        const auto current = [&] {
          return live->data.load() && no_ai && !no_ai->data.IsSet() &&
                 session->current();
        };
        const auto path =
            base::StrCat({"/api/magician/v2/executions/", execution});
        if (!current() ||
            !ScopedFeedRunAllows(*session, path, task, execution, action) ||
            !current()) {
          return false;
        }
        std::optional<credential::InboundHttp> result;
        if (action == WorkspaceFeedAction::kKeep) {
          auto input = base::WriteJson(
              base::DictValue().Set("expected_execution_id", execution));
          if (!input || !current()) {
            return false;
          }
          result = session->Request(
              "POST", base::StrCat({"/api/magician/v2/notes/keep/task/", task}),
              std::move(*input));
        } else {
          result =
              session->Request("POST", base::StrCat({path, "/cancel"}), {});
        }
        const size_t limit =
            action == WorkspaceFeedAction::kKeep ? 512 * 1024 : 4096;
        if (!result || result->status != 200 || result->body.size() > limit) {
          return false;
        }
        const auto body =
            base::JSONReader::ReadDict(result->body, base::JSON_PARSE_RFC);
        const auto* returned =
            body ? body->FindString("execution_id") : nullptr;
        if (!returned || *returned != execution) {
          return false;
        }
        if (action == WorkspaceFeedAction::kStop) {
          return body->FindBool("cancelled").value_or(false);
        }
        const auto* kept_task = body->FindString("task_id");
        return kept_task && *kept_task == task;
      },
      session, std::move(tab_live), std::move(no_ai), *task, *execution,
      action);
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          std::move(task_on_worker),
          base::BindOnce(
              [](std::unique_ptr<WorkspaceMutationSourceTab> source,
                 content::WeakDocumentPtr document,
                 base::WeakPtr<BrowserWindowInterface> owner,
                 scoped_refptr<startup::WorkspaceWindowSession> session,
                 SettingsReply reply, bool acknowledged) {
                auto* frame = document.AsRenderFrameHostIfValid();
                auto* window =
                    frame ? ReadyPackagedWorkspaceWindow(*frame) : nullptr;
                const bool settled =
                    acknowledged && source->live->data.load() && window &&
                    window == owner.get() &&
                    startup::WorkspaceSessionForWindow(*window) == session;
                Finish(false, std::move(reply),
                       base::DictValue().Set("ok", settled));
              },
              std::move(source), frame.GetWeakDocumentPtr(),
              window.GetWeakPtr(), std::move(session), std::move(done)))) {
    Finish(false, std::move(refused), WorkspaceRequestUnavailable());
  }
}

void RunWorkspaceCommand(content::RenderFrameHost& frame,
                         std::string_view command,
                         base::DictValue args,
                         SettingsReply reply) {
  if (command == "workspaceShellUpdates") {
    ReadWorkspaceShellUpdates(frame, args, std::move(reply));
    return;
  }
  if (command == "workspaceShellClose" && args.empty()) {
    if (auto* subscription =
            WorkspaceShellSubscription::GetForCurrentDocument(&frame)) {
      subscription->Retire();
    }
    std::move(reply).Run(base::DictValue().Set("ok", true));
    return;
  }
  auto* window = ReadyPackagedWorkspaceWindow(frame);
  auto session = window ? startup::WorkspaceSessionForWindow(*window) : nullptr;
  if (command == "workspacePickTurnAttachment") {
    const auto* session_id = args.FindString("sessionId");
    const auto* turn_id = args.FindString("turnId");
    auto* contents = content::WebContents::FromRenderFrameHost(&frame);
    auto* tab =
        contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
    if (!window || !session || args.size() != 2 || !session_id || !turn_id ||
        !base::Uuid::ParseLowercase(*turn_id).is_valid() ||
        WorkspaceChatSessionId(frame) != *session_id || !contents || !tab ||
        !tab->IsActivated() || !window->GetWindow() ||
        !window->GetWindow()->IsActive() ||
        contents->GetVisibility() != content::Visibility::VISIBLE ||
        magican::NoAiTab(contents)) {
      std::move(reply).Run(WorkspaceRequestUnavailable());
      return;
    }
    auto* state =
        WorkspaceTurnUploadState::GetOrCreateForCurrentDocument(&frame);
    state->Pick(frame, *window, std::move(session), *session_id, *turn_id,
                std::move(reply));
    return;
  }
  if (command == "workspaceQueueTurn") {
    const auto* session_id = args.FindString("sessionId");
    const auto* turn_id = args.FindString("turnId");
    const auto* text = args.FindString("text");
    const auto* handles = args.FindList("attachmentHandles");
    auto* contents = content::WebContents::FromRenderFrameHost(&frame);
    if (!window || !session || args.size() != 4 || !session_id || !turn_id ||
        !base::Uuid::ParseLowercase(*turn_id).is_valid() || !text || !handles ||
        WorkspaceChatSessionId(frame) != *session_id || !contents ||
        contents->GetVisibility() != content::Visibility::VISIBLE ||
        magican::NoAiTab(contents)) {
      std::move(reply).Run(WorkspaceRequestUnavailable());
      return;
    }
    auto* state = WorkspaceTurnUploadState::GetForCurrentDocument(&frame);
    if (!state) {
      std::move(reply).Run(WorkspaceRequestUnavailable());
      return;
    }
    state->Queue(frame, *turn_id, *text, *handles, std::move(reply));
    return;
  }
  if (command == "workspaceStopFeedRun" ||
      command == "workspaceKeepFeedResult") {
    if (!window || !session) {
      std::move(reply).Run(WorkspaceAuthorityChanged());
      return;
    }
    const auto action = command == "workspaceKeepFeedResult"
                            ? WorkspaceFeedAction::kKeep
                            : WorkspaceFeedAction::kStop;
    ApplyWorkspaceFeedAction(frame, *window, std::move(session), args, action,
                             std::move(reply));
    return;
  }
  if (command == "vibeOpenProject") {
    const auto* project = args.FindString("project");
    const auto* task = args.FindString("task");
    if (!session || window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
        !window->GetWindow() || !window->GetWindow()->IsActive() ||
        frame.IsErrorDocument() ||
        frame.GetLastCommittedURL().path() != "/vibe" ||
        args.size() != (task ? 2u : 1u) || !project ||
        !IsVibeDevSelector(*project) || (task && !IsVibeDevSelector(*task)) ||
        Pending().normal >= kMaxPendingOperations ||
        !frame.ConsumeTransientUserActivation()) {
      std::move(reply).Run(
          SettingsUiError("Project is unavailable in this workspace"));
      return;
    }
    VerifyAndOpenVibeDevProject(frame, *window, std::move(session), *project,
                               task ? *task : std::string(), std::move(reply));
    return;
  }
  const auto* method = args.FindString("method");
  const auto* path = args.FindString("path");
  const auto* body = args.FindString("body");
  if (command != "workspaceFetch" || !method || !path ||
      args.size() != (body ? 3u : 2u)) {
    std::move(reply).Run(WorkspaceRequestUnavailable());
    return;
  }
  auto* bound_window = PackagedWorkspaceWindow(frame);
  if (!bound_window || bound_window->IsDeleteScheduled() ||
      !base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces)) {
    std::move(reply).Run(WorkspaceAuthorityChanged());
    return;
  }
  if (!window) {
    std::move(reply).Run(WorkspaceRequestUnavailable());
    return;
  }
  if (!session) {
    std::move(reply).Run(WorkspaceAuthorityChanged());
    return;
  }
  const bool read = *method == "GET" && !body;
  const bool metadata_edit =
      *method == "PATCH" && body &&
      IsWorkspaceMetadataEdit(frame, session->workspace(), *path, *body);
  const bool chat_send =
      *method == "POST" && body && IsWorkspaceChatSend(frame, *path, *body);
  if ((!read && !metadata_edit && !chat_send) ||
      Pending().normal >= kMaxPendingOperations ||
      (chat_send && (!window->GetWindow() || !window->GetWindow()->IsActive() ||
                     !frame.ConsumeTransientUserActivation()))) {
    std::move(reply).Run(WorkspaceRequestUnavailable());
    return;
  }
  scoped_refptr<startup::CustodyLiveness> live;
  if (chat_send) {
    live = PackagedLoginDocument::GetOrCreateForCurrentDocument(&frame)->live;
  }
  ++Pending().normal;
  auto replies = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(
              [](scoped_refptr<startup::WorkspaceWindowSession> session,
                 scoped_refptr<startup::CustodyLiveness> live,
                 std::string method, std::string path, std::string body)
                  -> std::optional<credential::InboundHttp> {
                if (live && !live->data.load()) {
                  return std::nullopt;
                }
                return session->Request(method, path, std::move(body));
              },
              session, std::move(live), std::string(*method), std::string(*path),
              body ? std::string(*body) : std::string()),
          base::BindOnce(
              [](content::WeakDocumentPtr document,
                 base::WeakPtr<BrowserWindowInterface> owner,
                 scoped_refptr<startup::WorkspaceWindowSession> session,
                 SettingsReply reply,
                 std::optional<credential::InboundHttp> result) {
                auto* frame = document.AsRenderFrameHostIfValid();
                auto* window =
                    frame ? PackagedWorkspaceWindow(*frame) : nullptr;
                if (!window || window != owner.get() ||
                    window->IsDeleteScheduled() ||
                    !base::FeatureList::IsEnabled(
                        chrome::features::kMagicanWorkspaces) ||
                    startup::WorkspaceSessionForWindow(*window) != session) {
                  Finish(false, std::move(reply), WorkspaceAuthorityChanged());
                  return;
                }
                if (!result || ReadyPackagedWorkspaceWindow(*frame) != window) {
                  Finish(false, std::move(reply),
                         WorkspaceRequestUnavailable());
                  return;
                }
                Finish(false, std::move(reply),
                       base::DictValue()
                           .Set("ok", true)
                           .Set("status", result->status)
                           .Set("body", std::move(result->body)));
              },
              frame.GetWeakDocumentPtr(), window->GetWeakPtr(), session,
              std::move(replies.first)))) {
    Finish(false, std::move(replies.second), WorkspaceRequestUnavailable());
  }
}

// The same session supports writes and streaming for other surfaces. This
// document can ask only for bounded JSON projections needed by its host.
bool IsHostedWorkspaceReadPath(const GURL& source, std::string_view path) {
  constexpr std::string_view kApi = "/api/magician/v2/";
  if (path.size() > 4096 || !path.starts_with(kApi)) {
    return false;
  }
  const GURL url = source.Resolve(path);
  const auto pathname = url.path();
  if (!url.is_valid() || !url::Origin::Create(source).IsSameOriginWith(url) ||
      url.has_ref() || url.PathForRequest() != path ||
      !pathname.starts_with(kApi) ||
      pathname.find('%') != std::string_view::npos ||
      pathname.find("//") != std::string_view::npos) {
    return false;
  }
  const auto resource = pathname.substr(kApi.size());
  if (resource == "auth/session") {
    return !url.has_query();
  }
  if (source.path() == "/everyday-magic/selection") {
    return resource == "magic/read" || resource == "magic/settings";
  }
  if (resource == "ui/preferences") {
    return true;
  }
  if (source.path() == "/notifiers") {
    return resource == "media/voice/saved-tasks";
  }
  if (resource == "agents" || resource == "feed" || resource == "feed/counts" ||
      resource == "chat/models" || resource == "chat/sessions" ||
      resource == "media/providers") {
    return true;
  }
  constexpr std::string_view kChatSessions = "chat/sessions/";
  if (!resource.starts_with(kChatSessions)) {
    return false;
  }
  auto selector = resource.substr(kChatSessions.size());
  const auto slash = selector.find('/');
  const auto id = selector.substr(0, slash);
  return !id.empty() && id.size() <= 256 && id.front() != '.' &&
         std::ranges::all_of(id,
                             [](char c) {
                               return base::IsAsciiAlphaNumeric(c) ||
                                      c == '_' || c == '-' || c == '.';
                             }) &&
         (slash == std::string_view::npos ||
          selector.substr(slash) == "/messages" ||
          selector.substr(slash) == "/reference-catalog");
}

void ReadHostedWorkspaceProduct(content::RenderFrameHost& frame,
                                HostedWorkspaceDocument& document,
                                const base::DictValue& args,
                                SettingsReply reply) {
  const auto* method = args.FindString("method");
  const auto* path = args.FindString("path");
  if (args.size() != 2 || !method || *method != "GET" || !path ||
      !IsHostedWorkspaceReadPath(document.url, *path) ||
      Pending().normal >= kMaxPendingOperations) {
    std::move(reply).Run(WorkspaceRequestUnavailable());
    return;
  }
  // The panel waits for first layout before showing. Its identity probe can
  // settle during that layout, while product reads require a visible surface.
  const bool identity_probe = *path == "/api/magician/v2/auth/session";
  if (!CanReadHostedProduct(frame, document, identity_probe)) {
    std::move(reply).Run(WorkspaceRequestUnavailable());
    return;
  }
  // A paired window must use the device-pipe grant even when a local child
  // happens to exist. A missing grant never falls back to a different engine.
  if (!BrowserInitState::From(document.owner.get())
           ->magican_paired_product_key()
           .is_empty()) {
    std::move(reply).Run(WorkspaceRequestUnavailable());
    return;
  }
  auto session = startup::WorkspaceSessionForWindow(*document.owner);
  if (!session) {
    std::move(reply).Run(WorkspaceAuthorityChanged());
    return;
  }

  ++Pending().normal;
  auto [done, refused] = base::SplitOnceCallback(std::move(reply));
  auto document_live = document.RequestLifetime();
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(
              [](scoped_refptr<startup::WorkspaceWindowSession> session,
                 scoped_refptr<startup::CustodyLiveness> live,
                 const std::string& path) {
                return session->Request("GET", path, {}, live.get());
              },
              session, document_live, *path),
          base::BindOnce(
              [](content::WeakDocumentPtr source,
                 scoped_refptr<startup::WorkspaceWindowSession> session,
                 scoped_refptr<startup::CustodyLiveness> live,
                 bool identity_probe, SettingsReply reply,
                 std::optional<credential::InboundHttp> result) {
                auto* frame = source.AsRenderFrameHostIfValid();
                const auto* document =
                    frame
                        ? HostedWorkspaceDocument::GetForCurrentDocument(frame)
                        : nullptr;
                if (!document || !document->Current(*frame) ||
                    !document->owner ||
                    startup::WorkspaceSessionForWindow(*document->owner) !=
                        session) {
                  Finish(false, std::move(reply), WorkspaceAuthorityChanged());
                  return;
                }
                if (!result || !live->data.load() ||
                    !CanReadHostedProduct(*frame, *document, identity_probe)) {
                  Finish(false, std::move(reply),
                         WorkspaceRequestUnavailable());
                  return;
                }
                Finish(false, std::move(reply),
                       base::DictValue()
                           .Set("ok", true)
                           .Set("status", result->status)
                           .Set("body", std::move(result->body)));
              },
              frame.GetWeakDocumentPtr(), session, document_live,
              identity_probe, std::move(done)))) {
    Finish(false, std::move(refused), WorkspaceRequestUnavailable());
  }
}

}  // namespace

bool IsHostedWorkspaceProductFrame(content::RenderFrameHost& frame) {
  const auto& url = frame.GetLastCommittedURL();
  if (!IsActiveRegularPrimaryFrame(frame) || !frame.GetWebUI() ||
      frame.IsErrorDocument() || frame.GetParentOrOuterDocument() ||
      !chrome::IsPackagedMagicanUiUrl(url) ||
      !frame.GetLastCommittedOrigin().IsSameOriginWith(url) ||
      PackagedAppTabWindow(frame)) {
    return false;
  }
  auto* owner = HostedProductOwner(frame);
  if (!owner || !startup::RequiresWorkspaceWindowSession(*owner)) {
    return false;
  }
  if (composer::HostedComposerWindow(frame) ||
      composer::IsProfileComposerPanel(frame)) {
    return true;
  }
  return !url.has_query() && (url.path() == "/notifiers" ||
                              url.path() == "/everyday-magic/selection");
}

void AdmitHostedWorkspaceProductDocument(content::RenderFrameHost& frame) {
  if (auto* owner = HostedProductOwner(frame);
      owner && IsHostedWorkspaceProductFrame(frame)) {
    HostedWorkspaceDocument::CreateForCurrentDocument(&frame, *owner);
  }
}

void RunHostedWorkspaceProductCommand(content::RenderFrameHost& frame,
                                      std::string_view command,
                                      const base::DictValue& args,
                                      SettingsReply reply) {
  auto* document = HostedWorkspaceDocument::GetForCurrentDocument(&frame);
  if (!document || !document->Current(frame)) {
    std::move(reply).Run(WorkspaceAuthorityChanged());
    return;
  }
  if (command == "workspaceIdentity" && args.empty()) {
    std::move(reply).Run(ReadPackagedWorkspaceIdentity(frame));
    return;
  }
  if (command == "workspaceFetch") {
    ReadHostedWorkspaceProduct(frame, *document, args, std::move(reply));
    return;
  }
  if (command == "workspacePairedProductRead" ||
      command == "workspacePairedProductEvents" ||
      (command == "workspacePairedProductStatus" && args.empty())) {
    auto* window = PairedProductReadWindow(frame);
    auto* paired = window ? PairedProductWindow::For(*window) : nullptr;
    if (paired) {
      if (command == "workspacePairedProductStatus") {
        if (!paired->Current()) {
          paired->Invalidate();
        }
        std::move(reply).Run(paired->Projection());
      } else {
        paired->Read(frame, command, args, std::move(reply));
      }
      return;
    }
  }
  std::move(reply).Run(WorkspaceRequestUnavailable());
}

bool IsPairedProductFrame(content::RenderFrameHost& frame) {
  auto* window = PackagedWorkspaceWindow(frame);
  const auto* init = window ? BrowserInitState::From(window) : nullptr;
  return init && !init->magican_paired_product_key().is_empty();
}

void RunPairedProductWindowCommand(content::RenderFrameHost& frame,
                                   std::string_view command,
                                   const base::DictValue& args,
                                   SettingsReply reply) {
  if (command == "workspacePairedProductPickAttachment" ||
      command == "workspacePairedProductSend") {
    if (!IsPairedProductLanding(frame.GetLastCommittedURL()) ||
        !IsPairedProductFrame(frame)) {
      std::move(reply).Run(WorkspaceRequestUnavailable());
      return;
    }
    PairedChatDraft::GetOrCreateForCurrentDocument(&frame)->Run(
        frame, command, args, std::move(reply));
    return;
  }
  const bool status = command == "workspacePairedProductStatus";
  const bool create = command == "workspacePairedProductCreateChat";
  if (status || create || command == "workspacePairedProductRead" ||
      command == "workspacePairedProductEvents") {
    auto* window = ReadyPackagedWorkspaceWindow(frame);
    auto* paired = window ? PairedProductWindow::For(*window) : nullptr;
    if (!paired || !IsPairedProductLanding(frame.GetLastCommittedURL()) ||
        ((status || create) && !args.empty())) {
      std::move(reply).Run(SettingsUiError("Paired Workspace is unavailable."));
      return;
    }
    if (status) {
      paired->Check(frame, std::move(reply));
    } else if (create) {
      paired->CreateChat(frame, std::move(reply));
    } else {
      paired->Read(frame, command, args, std::move(reply));
    }
    return;
  }
  const bool chat_write = command == "workspacePairedProductOpen" &&
                          args.size() == 1 &&
                          args.FindBool("chatWrite").value_or(false);
  if (!args.empty() && !chat_write) {
    std::move(reply).Run(SettingsUiError("Paired Workspace is unavailable."));
    return;
  }
  auto* window = WorkspaceSyncWindow(frame);
  const auto workspace =
      window ? PairedWorkspaceForTabs(*window) : std::nullopt;
  if (!window) {
    window = PersonalSyncWindow(frame);
  }
  auto access = edge::GetSyncPipeAccess();
  auto routes =
      window ? ActivePairedTabsRoutes(*window->GetProfile()) : nullptr;
  const bool available =
      window && !IsPairedProductFrame(frame) && access && routes &&
      !access->owner_profile_path.empty() &&
      (workspace ||
       (!startup::RequiresWorkspaceWindowSession(*window) &&
        window->GetProfile()->GetPath() == access->owner_profile_path));
  if (command == "workspacePairedProductAvailable") {
    std::move(reply).Run(base::DictValue().Set("ok", available));
    return;
  }
  if (command != "workspacePairedProductOpen" || !available ||
      Pending().normal >= kMaxPendingOperations ||
      !frame.ConsumeTransientUserActivation()) {
    std::move(reply).Run(SettingsUiError("Paired Workspace is unavailable."));
    return;
  }
  routes->Refresh();
  PairedTabsWindow source{frame.GetWeakDocumentPtr(),
                          window->GetWeakPtr(),
                          workspace,
                          *access,
                          settings::EngineRouteRevision(),
                          routes->route_revision()};
  ++Pending().normal;
  auto [done, refused] = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
          base::BindOnce(&welcome::FetchPairedSyncOffer, std::move(*access),
                         std::nullopt),
          base::BindOnce(&FinishOpenPairedProduct, std::move(source),
                         std::move(routes), chat_write, std::move(done)))) {
    Finish(false, std::move(refused),
           SettingsUiError("Paired Workspace is unavailable."));
  }
}

std::optional<base::UnguessableToken> WorkspaceDocumentKey(
    content::RenderFrameHost& frame) {
  if (const auto* window = PackagedWorkspaceWindow(frame)) {
    if (const auto* init = BrowserInitState::From(window)) {
      if (!init->magican_paired_product_key().is_empty()) {
        return init->magican_paired_product_key();
      }
      return init->magican_workspace_session_key();
    }
  }
  return std::nullopt;
}

bool IsPackagedWorkspaceIdentityFrame(content::RenderFrameHost& frame) {
  const auto* window = PackagedAppTabWindow(frame);
  return window && !window->IsDeleteScheduled() &&
         window->GetType() == BrowserWindowInterface::TYPE_NORMAL;
}

base::DictValue ReadPackagedWorkspaceIdentity(content::RenderFrameHost& frame) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  if (!contents || contents->GetController().GetPendingEntry()) {
    return SettingsUiError("Workspace authority is unavailable");
  }
  auto* window = PackagedAppTabWindow(frame);
  if (!window) {
    window = composer::HostedConversationWindow(frame);
  }
  if (!window) {
    window = startup::DoorsOwnerForDocument(frame);
  }
  if (!window) {
    window = startup::WorkspaceHostedViewOwner(frame);
  }
  if (!window) {
    window = composer::HostedComposerWindow(frame);
  }
  if (!window && composer::IsProfileComposerPanel(frame)) {
    window = composer::PanelWorkspaceOwner(frame);
    if (!window) {
      return base::DictValue()
          .Set("ok", true)
          .Set("required", composer::PanelRequiresWorkspace(frame))
          .Set("bound", false);
    }
  }
  if (!window || window->IsDeleteScheduled() ||
      window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      !BrowserInitState::From(window)) {
    return SettingsUiError("Workspace authority is unavailable");
  }
  if (!BrowserInitState::From(window)->magican_paired_product_key().is_empty()) {
    return base::DictValue()
        .Set("ok", true)
        .Set("required", true)
        .Set("bound", false)
        .Set("nativeView", "paired-product");
  }
  if (!startup::RequiresWorkspaceWindowSession(*window)) {
    return base::DictValue()
        .Set("ok", true)
        .Set("required", false)
        .Set("bound", false);
  }
  const auto session =
      base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces)
          ? startup::WorkspaceSessionForWindow(*window)
          : nullptr;
  auto identity = base::DictValue()
                      .Set("ok", true)
                      .Set("required", true)
                      .Set("bound", !!session);
  if (session) {
    identity.Set("principal", session->roster().login_scope.principal);
    identity.Set("workspace", session->workspace().id);
    identity.Set("displayName", session->workspace().label);
  }
  return identity;
}

bool IsServerSettingsUrl(const GURL& url) {
  return url.is_valid() &&
         (url.SchemeIsHTTPOrHTTPS() || chrome::IsPackagedMagicanUiUrl(url)) &&
         !url.has_username() &&
         !url.has_password() &&
         (url.path() == "/settings" || url.path() == "/settings/");
}

bool IsPackagedVoiceSettingsFrame(content::RenderFrameHost& frame) {
  const GURL& url = frame.GetLastCommittedURL();
  return IsActiveRegularPrimaryFrame(frame) && frame.GetWebUI() &&
         chrome::IsPackagedMagicanUiUrl(url) &&
         frame.GetLastCommittedOrigin().IsSameOriginWith(url) &&
         (url.path() == "/settings/voice" || url.path() == "/settings/voice/");
}

namespace {

base::DictValue ReadWakeModelInventory() {
  const base::FilePath managed =
      helpers::Supervisor::DeviceWakeModelDirectory();
  // The managed device-local copy is the install the user keeps or removes;
  // the packaged bundle directory is the source and the fallback. The
  // effective pick matches the directory the wake detector runs.
  const base::FilePath model =
      helpers::Supervisor::EffectiveWakeModelDirectory();
  const bool managed_source = model == managed && !managed.empty();
  if (model.empty()) {
    return SettingsUiError("Wake model inventory unavailable");
  }
  // The directory and its browser-owned ancestors come from a fixed browser
  // path. Refuse linked assets instead of counting another directory.
  for (base::FilePath parent = model; parent != parent.DirName();
       parent = parent.DirName()) {
    if (base::IsLink(parent)) {
      return SettingsUiError("Wake model inventory unavailable");
    }
  }
  if (!base::PathExists(model)) {
    return base::DictValue()
        .Set("ok", true)
        .Set("installed", false)
        .Set("source", managed_source ? "managed" : "bundled");
  }

  const base::FilePath acoustic_model = model.Append("am").Append("final.mdl");
  const base::FilePath model_config = model.Append("conf").Append("model.conf");
  bool has_acoustic_model = false;
  bool has_model_config = false;
  constexpr size_t kMaxEntries = 2048;
  constexpr int64_t kMaxBytes = 1024 * 1024 * 1024;
  base::FileEnumerator entries(
      model, true,
      base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES |
          base::FileEnumerator::SHOW_SYM_LINKS,
      base::FilePath::StringType(), base::FileEnumerator::FolderSearchPolicy::ALL,
      base::FileEnumerator::ErrorPolicy::STOP_ENUMERATION);
  size_t count = 0;
  int64_t bytes = 0;
  for (base::FilePath item = entries.Next(); !item.empty();
       item = entries.Next()) {
    const auto info = entries.GetInfo();
    if (++count > kMaxEntries || S_ISLNK(info.stat().st_mode)) {
      return SettingsUiError("Wake model inventory unavailable");
    }
    if (info.IsDirectory()) {
      continue;
    }
    const int64_t size = info.GetSize();
    if (!S_ISREG(info.stat().st_mode) || size < 0 || size > kMaxBytes - bytes) {
      return SettingsUiError("Wake model inventory unavailable");
    }
    bytes += size;
    has_acoustic_model |= item == acoustic_model && size > 0;
    has_model_config |= item == model_config && size > 0;
  }
  if (entries.GetError() != base::File::FILE_OK) {
    return SettingsUiError("Wake model inventory unavailable");
  }
  if (!has_acoustic_model || !has_model_config) {
    return base::DictValue()
        .Set("ok", true)
        .Set("installed", false)
        .Set("source", managed_source ? "managed" : "bundled");
  }
  return base::DictValue()
      .Set("ok", true)
      .Set("installed", true)
      .Set("bytes", static_cast<double>(bytes))
      .Set("source", managed_source ? "managed" : "bundled");
}

base::DictValue InstallWakeModel() {
  if (!helpers::Supervisor::InstallDeviceWakeModel()) {
    return SettingsUiError("Wake model install failed");
  }
  return base::DictValue()
      .Set("ok", true)
      .Set("installed", true)
      .Set("source", "managed");
}

base::DictValue UninstallWakeModel() {
  if (!helpers::Supervisor::UninstallDeviceWakeModel()) {
    return SettingsUiError("Wake model uninstall failed");
  }
  return base::DictValue()
      .Set("ok", true)
      .Set("installed", false)
      .Set("source", "bundled");
}

constexpr char kWhisperModelUrl[] =
    "https://huggingface.co/ggerganov/whisper.cpp/resolve/"
    "fb5ed9369c26eaf08392504d8446da431e0fffb9/ggml-base.en.bin";
constexpr char kWhisperModelSha256[] =
    "a03779c86df3323075f5e796cb2ce5029f00ec8869eee3fdfb897afe36c6d002";
constexpr int64_t kWhisperModelMaxBytes = 160 * 1024 * 1024;

base::FilePath WhisperModelPath() {
  base::FilePath user_data;
  if (!base::PathService::Get(chrome::DIR_USER_DATA, &user_data) ||
      user_data.empty()) {
    return {};
  }
  return user_data.Append("Whisper").Append("ggml-base.en.bin");
}

bool IsWhisperArtifactUrl(const GURL& url) {
  return url.SchemeIs("https") && !url.has_username() &&
         !url.has_password() &&
         (url.host() == "huggingface.co" ||
          url.host() == "us.aws.cdn.hf.co");
}

bool& WhisperRedirectsAllowed() {
  static bool allowed = false;
  return allowed;
}

bool WhisperPathHasNoLinks(const base::FilePath& path) {
  if (path.empty()) {
    return false;
  }
  for (base::FilePath parent = path; !parent.empty();
       parent = parent.DirName()) {
    if (base::IsLink(parent)) {
      return false;
    }
    if (parent == parent.DirName()) {
      break;
    }
  }
  return true;
}

bool HasPinnedWhisperModel(const base::FilePath& path, int64_t* size_out) {
  base::File::Info info;
  if (!WhisperPathHasNoLinks(path) || !base::GetFileInfo(path, &info) ||
      info.is_directory || info.size <= 0 ||
      info.size > kWhisperModelMaxBytes) {
    return false;
  }
  base::File file(path, base::File::FLAG_OPEN | base::File::FLAG_READ);
  if (!file.IsValid() || file.GetLength() != info.size) {
    return false;
  }
  auto hash = crypto::SecureHash::Create(crypto::SecureHash::SHA256);
  std::array<uint8_t, 64 * 1024> buffer;
  int64_t remaining = info.size;
  while (remaining > 0) {
    const int read = file.ReadAtCurrentPos(
        reinterpret_cast<char*>(buffer.data()),
        static_cast<int>(std::min<int64_t>(remaining, buffer.size())));
    if (read <= 0) {
      return false;
    }
    hash->Update(base::span(buffer).first(static_cast<size_t>(read)));
    remaining -= read;
  }
  std::array<uint8_t, crypto::kSHA256Length> digest;
  hash->Finish(digest);
  if (base::ToLowerASCII(base::HexEncode(digest)) != kWhisperModelSha256) {
    return false;
  }
  *size_out = info.size;
  return true;
}

base::DictValue ReadWhisperModelInventory() {
  const base::FilePath path = WhisperModelPath();
  if (path.empty() || !WhisperPathHasNoLinks(path)) {
    return SettingsUiError("Whisper model inventory unavailable");
  }
  int64_t size = 0;
  const bool installed = HasPinnedWhisperModel(path, &size);
  return base::DictValue()
      .Set("ok", true)
      .Set("installed", installed)
      .Set("usable", false)
      .Set("bytes", installed ? base::Value(static_cast<double>(size))
                               : base::Value())
      .Set("detail", installed
                          ? "Stored on this device; the transcription runtime "
                            "is not linked in this build."
                          : "Not downloaded on this device; the transcription "
                            "runtime is not linked in this build.");
}

bool InstallVerifiedWhisperModel(const base::FilePath& temporary) {
  const base::FilePath destination = WhisperModelPath();
  int64_t ignored_size = 0;
  if (!HasPinnedWhisperModel(temporary, &ignored_size) ||
      destination.empty() || !WhisperPathHasNoLinks(destination) ||
      !base::CreateDirectory(destination.DirName()) ||
      !WhisperPathHasNoLinks(destination.DirName()) ||
      !base::ReplaceFile(temporary, destination, nullptr)) {
    base::DeleteFile(temporary);
    return false;
  }
  return HasPinnedWhisperModel(destination, &ignored_size);
}

bool RemoveWhisperModel() {
  const base::FilePath path = WhisperModelPath();
  base::File::Info info;
  if (path.empty() || !WhisperPathHasNoLinks(path) ||
      !base::GetFileInfo(path, &info) || info.is_directory) {
    return false;
  }
  return base::DeleteFile(path) && !base::PathExists(path);
}

std::unique_ptr<network::SimpleURLLoader>& WhisperModelLoader() {
  static base::NoDestructor<std::unique_ptr<network::SimpleURLLoader>> loader;
  return *loader;
}

struct WhisperModelDownloadOperation {
  content::WeakDocumentPtr document;
  SettingsReply reply;
  base::FilePath temporary;
};

std::unique_ptr<WhisperModelDownloadOperation>& WhisperModelOperation() {
  static base::NoDestructor<std::unique_ptr<WhisperModelDownloadOperation>>
      operation;
  return *operation;
}

constexpr net::NetworkTrafficAnnotationTag kWhisperModelTraffic =
    net::DefineNetworkTrafficAnnotation("magican_device_whisper_model", R"(
      semantics {
        sender: "Magican device-local Whisper model"
        description: "Downloads the user-requested, pinned English Whisper model."
        trigger: "The user selects Download in Settings > Voice."
        data: "No user data is sent; the request fetches a public model artifact."
        destination: OTHER
      }
      policy {
        cookies_allowed: NO
        setting: "The model is optional and is downloaded only after an explicit user action."
        policy_exception_justification: "Not implemented."
      })");

void OnWhisperModelDownloaded(base::FilePath temporary) {
  if (!WhisperModelOperation()) {
    if (!temporary.empty()) {
      base::DeleteFile(temporary);
    }
    return;
  }
  auto operation = std::move(WhisperModelOperation());
  const base::FilePath expected_temporary = operation->temporary;
  const bool approved_final_url = WhisperModelLoader() &&
                                  WhisperRedirectsAllowed() &&
                                  IsWhisperArtifactUrl(
                                      WhisperModelLoader()->GetFinalURL());
  WhisperModelLoader().reset();
  WhisperRedirectsAllowed() = false;
  if (temporary.empty() || temporary != expected_temporary ||
      !approved_final_url) {
    base::DeleteFile(expected_temporary);
    Finish(false, std::move(operation->reply),
           SettingsUiError("Whisper download failed"));
    return;
  }
  auto replies = base::SplitOnceCallback(std::move(operation->reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&InstallVerifiedWhisperModel, expected_temporary),
          base::BindOnce(
              [](content::WeakDocumentPtr document, SettingsReply reply,
                 bool installed) {
                auto* frame = document.AsRenderFrameHostIfValid();
                if (!frame || !IsPackagedVoiceSettingsFrame(*frame)) {
                  Finish(false, std::move(reply), SettingsUiError(kUnavailable));
                } else if (!installed) {
                  Finish(false, std::move(reply),
                         SettingsUiError("Whisper model integrity check failed"));
                } else {
                  Finish(false, std::move(reply),
                         base::DictValue().Set("ok", true));
                }
              },
              operation->document, std::move(replies.first)))) {
    base::DeleteFile(expected_temporary);
    Finish(false, std::move(replies.second), SettingsUiError(kUnavailable));
  }
}

void DownloadWhisperModel(content::RenderFrameHost& frame,
                          base::DictValue args,
                          SettingsReply reply) {
  auto* context = frame.GetBrowserContext();
  const base::FilePath path = WhisperModelPath();
  if (!IsPackagedVoiceSettingsFrame(frame) || !args.empty() ||
      !frame.ConsumeTransientUserActivation() ||
      Pending().normal >= kMaxPendingOperations || WhisperModelLoader() ||
      !context || path.empty() || !WhisperPathHasNoLinks(path) ||
      !base::CreateDirectory(path.DirName())) {
    std::move(reply).Run(SettingsUiError(kUnavailable));
    return;
  }
  auto* partition = context->GetDefaultStoragePartition();
  auto factory = partition ? partition->GetURLLoaderFactory() : nullptr;
  if (!factory) {
    std::move(reply).Run(SettingsUiError("Whisper download is unavailable"));
    return;
  }
  base::FilePath temporary;
  if (!base::CreateTemporaryFileInDir(path.DirName(), &temporary)) {
    std::move(reply).Run(SettingsUiError("Whisper download is unavailable"));
    return;
  }
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = GURL(kWhisperModelUrl);
  request->method = "GET";
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->load_flags = net::LOAD_DISABLE_CACHE;
  auto loader = network::SimpleURLLoader::Create(std::move(request),
                                                  kWhisperModelTraffic);
  loader->SetTimeoutDuration(base::Minutes(10));
  loader->SetOnRedirectCallback(base::BindRepeating(
      [](const GURL&, const net::RedirectInfo& redirect,
         const network::mojom::URLResponseHead&,
         std::vector<std::string>* removed_headers) {
        removed_headers->push_back("Authorization");
        removed_headers->push_back("Cookie");
        removed_headers->push_back("Proxy-Authorization");
        if (IsWhisperArtifactUrl(redirect.new_url)) {
          return;
        }
        WhisperRedirectsAllowed() = false;
        if (!WhisperModelOperation()) {
          return;
        }
        auto operation = std::move(WhisperModelOperation());
        base::FilePath temporary = operation->temporary;
        SettingsReply reply = std::move(operation->reply);
        // Deleting the loader in this callback prevents SimpleURLLoader from
        // following the refused redirect. This callback then owns settlement.
        WhisperModelLoader().reset();
        base::DeleteFile(temporary);
        Finish(false, std::move(reply),
               SettingsUiError("Whisper download redirect refused"));
      }));
  ++Pending().normal;
  WhisperRedirectsAllowed() = true;
  auto operation = std::make_unique<WhisperModelDownloadOperation>();
  operation->document = frame.GetWeakDocumentPtr();
  operation->reply = std::move(reply);
  operation->temporary = temporary;
  WhisperModelOperation() = std::move(operation);
  WhisperModelLoader() = std::move(loader);
  WhisperModelLoader()->DownloadToFile(
      factory.get(), base::BindOnce(&OnWhisperModelDownloaded), temporary,
      kWhisperModelMaxBytes);
}

void RunVoiceSettingsVerb(content::RenderFrameHost& frame,
                          base::DictValue args,
                          bool require_activation,
                          base::OnceCallback<base::DictValue()> verb,
                          SettingsReply reply) {
  if (!IsPackagedVoiceSettingsFrame(frame) || !args.empty() ||
      Pending().normal >= kMaxPendingOperations ||
      (require_activation && !frame.ConsumeTransientUserActivation())) {
    std::move(reply).Run(SettingsUiError(kUnavailable));
    return;
  }
  ++Pending().normal;
  auto replies = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
          std::move(verb),
          base::BindOnce(
              [](content::WeakDocumentPtr document, SettingsReply reply,
                 base::DictValue result) {
                auto* frame = document.AsRenderFrameHostIfValid();
                if (!frame || !IsPackagedVoiceSettingsFrame(*frame)) {
                  result = SettingsUiError(kUnavailable);
                }
                Finish(false, std::move(reply), std::move(result));
              },
              frame.GetWeakDocumentPtr(), std::move(replies.first)))) {
    Finish(false, std::move(replies.second), SettingsUiError(kUnavailable));
  }
}

}  // namespace

void CheckServerSettingsOrigin(content::RenderFrameHost& frame,
                               base::OnceCallback<void(bool)> reply) {
  if (composer::IsLoomConversationHost(frame) ||
      composer::IsPanelSearchConversationHost(frame)) {
    std::move(reply).Run(true);
    return;
  }
  const auto surface = GetSettingsSurface(frame);
  if (!surface) {
    std::move(reply).Run(false);
    return;
  }
  if (*surface != SettingsSurface::kServerSettings &&
      *surface != SettingsSurface::kLocalLogin) {
    std::move(reply).Run(true);
    return;
  }
  const GURL origin = frame.GetLastCommittedOrigin().GetURL();
  if (chrome::IsPackagedMagicanUiUrl(origin) && frame.GetWebUI()) {
    std::move(reply).Run(true);
    return;
  }
  if (*surface == SettingsSurface::kServerSettings &&
      IsUiOriginOverride(origin)) {
    std::move(reply).Run(true);
    return;
  }
  if (Pending().normal >= kMaxPendingOperations) {
    std::move(reply).Run(false);
    return;
  }
  ++Pending().normal;
  auto replies = base::SplitOnceCallback(std::move(reply));
  // UrlSessionTransport::Send waits on a WaitableEvent. MayBlock alone
  // still disallows that wait.
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(
              [](GURL origin, GURL browser_edge_origin) {
                return IsConnectedSettingsOrigin(
                    origin, edge::ReadSelectedSettingsEngine(),
                    browser_edge_origin);
              },
              origin, EnrolledEdgeOrigin(EdgeStatusForFrame(frame))),
          base::BindOnce(
              [](base::OnceCallback<void(bool)> reply, bool allowed) {
                --Pending().normal;
                std::move(reply).Run(allowed);
              },
              std::move(replies.first)))) {
    --Pending().normal;
    std::move(replies.second).Run(false);
  }
}

bool IsLocalSettingsUrl(const GURL& url) {
  // `/` is This Mac. `/sync` is Magican Sync. Nothing else on this host, and
  // no query, so a crafted URL cannot ride the settings command channel.
  return url.SchemeIs(content::kChromeUIScheme) &&
         url.host() == kSettingsHost && !url.has_query() &&
         (url.path() == "/" || url.path() == "/sync");
}

bool IsActiveRegularPrimaryFrame(content::RenderFrameHost& frame) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord() &&
         contents && contents->GetPrimaryMainFrame() == &frame &&
         frame.IsActive();
}

std::optional<SettingsSurface> GetSettingsSurface(
    content::RenderFrameHost& frame) {
  if (!IsActiveRegularPrimaryFrame(frame)) {
    return std::nullopt;
  }
  const auto& url = frame.GetLastCommittedURL();
  if (!frame.GetLastCommittedOrigin().IsSameOriginWith(url)) {
    return std::nullopt;
  }
  if (PackagedWorkspaceWindow(frame)) {
    return SettingsSurface::kWorkspace;
  }
  if (IsPackagedVoiceSettingsFrame(frame)) {
    return SettingsSurface::kVoiceSettings;
  }
  if (startup::IsVibeDevTerminalDocument(frame)) {
    return SettingsSurface::kVibeDevTerminal;
  }
  if (IsLocalSettingsUrl(url) && frame.GetWebUI()) {
    return SettingsSurface::kThisMac;
  }
  if (url.SchemeIs(content::kChromeUIScheme) && url.host() == "magican-setup" &&
      url.path() == "/" && frame.GetWebUI()) {
    return SettingsSurface::kSetup;
  }
  if (url == GURL("chrome://magican-run/") && frame.GetWebUI()) {
    return SettingsSurface::kRunSetup;
  }
  if (drop_lite::DropLiteDocument::IsCandidate(frame)) {
    return SettingsSurface::kDropLite;
  }
  if (IsServerSettingsUrl(url)) {
    return SettingsSurface::kServerSettings;
  }
  if (((url.SchemeIsHTTPOrHTTPS() && IsLoopback(url)) ||
       (chrome::IsPackagedMagicanUiUrl(url) && frame.GetWebUI())) &&
      !url.has_username() &&
      !url.has_password() &&
      (url.path() == "/login" || url.path() == "/login/")) {
    return SettingsSurface::kLocalLogin;
  }
  auto* box = shell::MagicanQuickBox::FromWebContents(
      content::WebContents::FromRenderFrameHost(&frame));
  return box && box->IsHudFrame(&frame)
             ? std::make_optional(SettingsSurface::kHud)
             : std::nullopt;
}

bool CanRecoverChromiumProfile(content::RenderFrameHost& frame) {
  const auto& url = frame.GetLastCommittedURL();
  if (!base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces) ||
      !frame.GetWebUI() || frame.IsErrorDocument() ||
      frame.GetParentOrOuterDocument() ||
      !chrome::IsPackagedMagicanUiUrl(url) ||
      (url.path() != "/settings" && url.path() != "/settings/")) {
    return false;
  }
  auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
  if (!profile || !profile->IsRegularProfile() || profile->IsOffTheRecord() ||
      profile->IsEnterpriseIsolatedModeProfile() || profile->ShutdownStarted()) {
    return false;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* collection = GlobalBrowserCollection::GetInstance();
  auto* window = collection && contents
                     ? collection->FindBrowserWithTab(contents)
                     : nullptr;
  return window && !window->IsDeleteScheduled() &&
         window->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
         window->GetProfile() == profile && window->GetTabStripModel() &&
         window->GetTabStripModel()->GetActiveWebContents() == contents &&
         window->GetWindow() && window->GetWindow()->IsActive() &&
         !contents->GetController().GetPendingEntry();
}

base::DictValue SettingsUiError(std::string_view error) {
  return base::DictValue().Set("ok", false).Set("error", error);
}

void RunSettingsUiCommand(content::RenderFrameHost& frame,
                          std::string_view name,
                          base::DictValue args,
                          SettingsReply reply) {
  if (name == "pairedOwnerApprovalList" ||
      name == "pairedOwnerApprovalDecide") {
    RunPairedOwnerApproval(frame, name == "pairedOwnerApprovalDecide", args,
                           std::move(reply));
    return;
  }
  if (name == "confirmWorkspaceSpend") {
    ConfirmWorkspaceSpend(frame, args, std::move(reply));
    return;
  }
  if (name == "getWakeModelInventory") {
    RunVoiceSettingsVerb(frame, std::move(args), /*require_activation=*/false,
                         base::BindOnce(&ReadWakeModelInventory),
                         std::move(reply));
    return;
  }
  if (name == "installWakeModel") {
    RunVoiceSettingsVerb(frame, std::move(args), /*require_activation=*/true,
                         base::BindOnce(&InstallWakeModel),
                         std::move(reply));
    return;
  }
  if (name == "uninstallWakeModel") {
    RunVoiceSettingsVerb(frame, std::move(args), /*require_activation=*/true,
                         base::BindOnce(&UninstallWakeModel),
                         std::move(reply));
    return;
  }
  if (name == "getWhisperModelInventory") {
    RunVoiceSettingsVerb(frame, std::move(args), /*require_activation=*/false,
                         base::BindOnce(&ReadWhisperModelInventory),
                         std::move(reply));
    return;
  }
  if (name == "downloadWhisperModel") {
    DownloadWhisperModel(frame, std::move(args), std::move(reply));
    return;
  }
  if (name == "removeWhisperModel") {
    RunVoiceSettingsVerb(
        frame, std::move(args), /*require_activation=*/true,
        base::BindOnce([] {
          return base::DictValue()
              .Set("ok", true)
              .Set("removed", RemoveWhisperModel());
        }),
        std::move(reply));
    return;
  }
  if (name == "workspaceMetadataChanged") {
    const auto& url = frame.GetLastCommittedURL();
    const auto* workspace = args.FindString("workspace");
    if (!GetSettingsSurface(frame) ||
        !base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces) ||
        !chrome::IsPackagedMagicanUiUrl(url) || !frame.GetWebUI() ||
        (url.path() != "/settings" && url.path() != "/settings/") ||
        args.size() != 1 || !workspace || workspace->empty() ||
        workspace->size() > 32 ||
        !std::ranges::all_of(*workspace, [](char c) {
          return base::IsAsciiLower(c) || base::IsAsciiDigit(c) || c == '_' ||
                 c == '-';
        })) {
      std::move(reply).Run(SettingsUiError(kUnavailable));
      return;
    }
    auto* contents = content::WebContents::FromRenderFrameHost(&frame);
    auto* window =
        GlobalBrowserCollection::GetInstance()->FindBrowserWithTab(contents);
    if (!window || window->IsDeleteScheduled() ||
        window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
        contents->GetController().GetPendingEntry()) {
      std::move(reply).Run(SettingsUiError(kUnavailable));
      return;
    }
    const auto session = startup::WorkspaceSessionForWindow(*window);
    if (!session && startup::RequiresWorkspaceWindowSession(*window)) {
      std::move(reply).Run(SettingsUiError(kUnavailable));
      return;
    }
    const auto& path = session ? session->roster().login_owner.path
                               : window->GetProfile()->GetPath();
    startup::NotifyWorkspaceMetadataChanged(path, *workspace);
    std::move(reply).Run(base::DictValue().Set("ok", true));
    return;
  }
  const auto surface = GetSettingsSurface(frame);
  if (!surface || *surface == SettingsSurface::kVoiceSettings) {
    std::move(reply).Run(SettingsUiError(kUnavailable));
    return;
  }
  if (name == "profileRecoveryAvailable" || name == "openProfileRecovery") {
    if (!args.empty()) {
      std::move(reply).Run(SettingsUiError(kBadArguments));
      return;
    }
    const bool available = CanRecoverChromiumProfile(frame);
    if (name == "profileRecoveryAvailable") {
      std::move(reply).Run(
          base::DictValue().Set("ok", true).Set("available", available));
      return;
    }
    if (!available || !frame.ConsumeTransientUserActivation()) {
      std::move(reply).Run(SettingsUiError("Profile recovery is unavailable"));
      return;
    }
    ProfilePicker::Show(ProfilePicker::Params::FromEntryPoint(
        ProfilePicker::EntryPoint::kProfileMenuManageProfiles));
    std::move(reply).Run(base::DictValue().Set("ok", true));
    return;
  }
  if (name == "readVibeDevLocalPreview" || name == "readVibeDevPreviewFrame") {
    ReadVerifiedVibeDevPreview(frame, args, name == "readVibeDevPreviewFrame",
                               std::move(reply));
    return;
  }
  if (name == "vibeTerminalFocus") {
    const auto focused = args.FindBool("focused");
    const bool accepted = args.size() == 1 && focused &&
                          startup::ReportVibeDevTerminalFocus(frame, *focused);
    std::move(reply).Run(base::DictValue().Set("ok", accepted));
    return;
  }
  if (*surface == SettingsSurface::kWorkspace) {
    if (name.starts_with("workspaceSync")) {
      RunWorkspaceSyncCommand(frame, name, std::move(args), std::move(reply));
    } else {
      RunWorkspaceCommand(frame, name, std::move(args), std::move(reply));
    }
    return;
  }
  if (*surface == SettingsSurface::kServerSettings &&
      name.starts_with("workspaceSync")) {
    RunPersonalSyncTabsCommand(frame, name, args, std::move(reply));
    return;
  }
  if (*surface == SettingsSurface::kVibeDevTerminal) {
    std::move(reply).Run(SettingsUiError(kUnavailable));
    return;
  }
  const auto command = ParseCommand(name);
  if (!command || !AllowsCommand(*surface, *command) ||
      !ValidArgs(*command, args)) {
    std::move(reply).Run(SettingsUiError(kBadArguments));
    return;
  }
  if (((IsMacosPairingCommand(*command) &&
        *command != Command::kMacosPairingStatus) ||
       *command == Command::kAndroidBootstrapBegin ||
       *command == Command::kAndroidBootstrapConfirm ||
       AndroidEnrollmentCommand(*command) ||
       AndroidAuthorityCommand(*command)) &&
      !frame.ConsumeTransientUserActivation()) {
    std::move(reply).Run(SettingsUiError("Select the owner action in This Mac"));
    return;
  }
  const GURL caller_origin = (*surface == SettingsSurface::kServerSettings ||
                              *surface == SettingsSurface::kLocalLogin)
                                 ? frame.GetLastCommittedOrigin().GetURL()
                                 : GURL();
  if (*command == Command::kEngineSignIn &&
      ((!IsLoopback(caller_origin) &&
        !chrome::IsPackagedMagicanUiUrl(caller_origin)) ||
       !frame.ConsumeTransientUserActivation())) {
    std::move(reply).Run(SettingsUiError("Select Sign in on this Mac"));
    return;
  }
  if (*command == Command::kGetEdgeClientStatus) {
    if (caller_origin.is_empty()) {
      auto& profile = *Profile::FromBrowserContext(frame.GetBrowserContext());
      std::move(reply).Run(edge::GetPublicEdgeStatus(profile));
      return;
    }
    reply = base::BindOnce(&ReplyEdgeStatusIfCurrent,
                           frame.GetWeakDocumentPtr(), std::move(reply));
  }
  const auto edge_state = EdgeStatusForFrame(frame);
  const GURL browser_edge_origin = EnrolledEdgeOrigin(edge_state);
  const bool edge_action = IsEdgeAction(*command);
  if (edge_action && (!edge_state.owner || edge_state.working ||
                      !frame.ConsumeTransientUserActivation())) {
    std::move(reply).Run(SettingsUiError(
        "Select an Edge action in Settings while the browser owns Edge"));
    return;
  }
  if (*command == Command::kOpenSkillsEnvironment) {
    if (frame.GetLastCommittedURL().path() != "/" ||
        !frame.ConsumeTransientUserActivation()) {
      std::move(reply).Run(SettingsUiError(kUnavailable));
      return;
    }
    reply = base::BindOnce(
        [](content::WeakDocumentPtr document, uint64_t route_revision,
           SettingsReply reply, base::DictValue result) {
          if (settings::EngineRouteRevision() != route_revision) {
            std::move(reply).Run(SettingsUiError(kUnavailable));
            return;
          }
          OpenSettingsIfCurrent(std::move(document), {}, std::move(reply),
                                std::move(result));
        },
        frame.GetWeakDocumentPtr(), settings::EngineRouteRevision(),
        std::move(reply));
  } else if (*command == Command::kOpenThisMacSettings ||
      *command == Command::kOpenSharedSettings) {
    const auto* section = args.FindString("section");
    reply =
        base::BindOnce(&OpenSettingsIfCurrent, frame.GetWeakDocumentPtr(),
                       section ? *section : std::string(), std::move(reply));
  }
  const bool local_approval =
      IsSetupTokenChange(*command) || IsCuaDriverSetup(*command);
  if (local_approval && frame.GetLastCommittedURL().path() != "/") {
    std::move(reply).Run(SettingsUiError(kUnavailable));
    return;
  }
  const bool authorization =
      *command == Command::kCredentialAuthorize || local_approval;
  if (authorization) {
    if (Pending().authorization || !frame.ConsumeTransientUserActivation()) {
      std::move(reply).Run(SettingsUiError(
          local_approval
              ? "Select the action in This Mac to continue"
              : "Select Authorize in Settings to approve a saved credential"));
      return;
    }
    Pending().authorization = true;
  } else {
    if (Pending().normal >= kMaxPendingOperations) {
      std::move(reply).Run(SettingsUiError("Magican Settings is busy"));
      return;
    }
    ++Pending().normal;
  }

  if (*command == Command::kEngineSignIn &&
      *surface == SettingsSurface::kLocalLogin &&
      chrome::IsPackagedMagicanUiUrl(caller_origin)) {
    StartPackagedLogin(frame, std::move(args), std::move(reply));
    return;
  }

  if (*command == Command::kOpenDrawOverlay) {
#if BUILDFLAG(IS_MAC)
    // Best effort: this acknowledges the queued request, not presentation.
    menus::PostDrawOverlayOpen();
    Finish(false, std::move(reply), base::DictValue().Set("ok", true));
#else
    Finish(false, std::move(reply),
           SettingsUiError("Draw is not available on this computer"));
#endif
    return;
  }

  if (*command == Command::kSetTutorAudioFocus ||
      *command == Command::kSetShortcutRecording ||
      *command == Command::kGetHotkeyMapping ||
      *command == Command::kRunVoiceRecordingTest) {
    auto* supervisor = helpers::Supervisor::Get();
    if (!supervisor) {
      Finish(false, std::move(reply),
             SettingsUiError("The voice helper is unavailable"));
      return;
    }
    if (*command == Command::kSetTutorAudioFocus) {
      supervisor->SetTutorAudioFocus(*args.FindBool("active"));
      Finish(false, std::move(reply), base::DictValue().Set("ok", true));
      return;
    }
    if (*command == Command::kSetShortcutRecording) {
      const content::GlobalRenderFrameHostId global = frame.GetGlobalId();
      supervisor->SetShortcutRecording(
          *args.FindBool("recording"),
          {global.child_id.GetUnsafeValue(), global.frame_routing_id});
      Finish(false, std::move(reply), base::DictValue().Set("ok", true));
      return;
    }
    if (*command == Command::kGetHotkeyMapping) {
      auto mapping = supervisor->GetGestureMapping();
      shell::AddComposerShortcutMapping(mapping);
      shell::AddVoiceChordMapping(mapping);
      Finish(
          false, std::move(reply),
          base::DictValue().Set("ok", true).Set("mapping", std::move(mapping)));
      return;
    }
    if (supervisor->RecordingTestInFlight()) {
      Finish(false, std::move(reply),
             SettingsUiError("A recording test is already running."));
      return;
    }
    auto finish = base::BindOnce(&Finish, false, std::move(reply));
    if (!supervisor->StartRecordingTest(&finish)) {
      if (finish) {
        std::move(finish).Run(
            SettingsUiError(supervisor->RecordingTestInFlight()
                                ? "A recording test is already running."
                                : "The voice recording test is unavailable."));
      }
    }
    return;
  }

  if (edge_action) {
    auto replies = base::SplitOnceCallback(std::move(reply));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            base::BindOnce(
                [](GURL origin, GURL caller_origin, GURL browser_edge_origin) {
                  if (!caller_origin.is_empty() &&
                      !IsUiOriginOverride(caller_origin) &&
                      !IsConnectedSettingsOrigin(caller_origin, origin,
                                                 browser_edge_origin)) {
                    return false;
                  }
                  return ReadBrowserEngineSession(origin).has_value();
                },
                edge_state.origin, caller_origin, browser_edge_origin),
            base::BindOnce(&FinishEdgeAction, frame.GetWeakDocumentPtr(),
                           *command, edge_state.origin, edge_state.workspace,
                           edge_state.device_id, args.FindBool("allowed"),
                           std::move(replies.first)))) {
      Finish(false, std::move(replies.second), SettingsUiError(kUnavailable));
    }
    return;
  }

  const auto& profile_path =
      Profile::FromBrowserContext(frame.GetBrowserContext())->GetPath();
  startup::CustodyTicket custody_ticket;
  if (IsCuaDriverSetup(*command) ||
      *command == Command::kGetSelectedEngineState) {
    custody_ticket =
        startup::ObserveCustody(startup::MakeCustodyOwner(profile_path));
    custody_ticket.document =
        PackagedLoginDocument::GetOrCreateForCurrentDocument(&frame)->live;
  }
  auto replies = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&RunBlocking, *command, std::move(args),
                         browser_edge_origin, caller_origin, *surface,
                         profile_path, std::move(custody_ticket)),
          base::BindOnce(&Finish, authorization, std::move(replies.first)))) {
    Finish(authorization, std::move(replies.second),
           SettingsUiError(kUnavailable));
  }
}

}  // namespace magican::settings_ui
