// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_PLAN_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_PLAN_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/settings/settings_document.h"

// The pure half of Tauri's setup commands (setup.rs, commands.rs:1569-1620):
// arguments, the selected configuration, and the JSON the screens read.
namespace magican::runtime {

// SetupPlacement (setup.rs:20-27), by its serde snake_case id.
enum class SetupPlacement {
  kManagedContainer,
  kNativeInstall,
  kExistingLocal,
  kRemote,
};
std::string_view SetupPlacementId(SetupPlacement placement);
std::optional<SetupPlacement> SetupPlacementFromId(std::string_view id);

// SetupSelection (setup.rs:48-55).
struct SetupSelection {
  SetupPlacement placement = SetupPlacement::kManagedContainer;
  std::optional<std::string> engine_url;
  std::optional<std::string> data_root;
};

// The invoke arguments, by Tauri's camelCase keys. Optional values may be
// absent or null. Unlike serde, any key the screens do not send is refused.
// apply_setup_selection: {"selection": {...}} (Setup.svelte:185-191).
std::optional<SetupSelection> ParseApplySetupArgs(const base::Value* args);

// approve_setup: {"selection": {...}, "replaceExistingContainer": bool}
// (Setup.svelte:243-250, commands.rs:1569-1573).
struct ApproveSetupArgs {
  SetupSelection selection;
  bool replace_existing_container = false;
};
std::optional<ApproveSetupArgs> ParseApproveSetupArgs(const base::Value* args);

// finish_setup: {"capabilitiesCompleted": bool, "continueWithAssistant":
// bool} (App.svelte:94-96, setup.rs:241-246).
struct FinishSetupArgs {
  bool capabilities_completed = false;
  bool continue_with_assistant = false;
};
std::optional<FinishSetupArgs> ParseFinishSetupArgs(const base::Value* args);

// current_placement (setup.rs:69-79).
SetupPlacement CurrentSetupPlacement(const RuntimeConfig& config,
                                     bool installed_by_desktop);

// configured_for_selection (setup.rs:126-186) over the fields the browser
// reads: the data folder, manage_runtime_stack and the engine origin.
base::expected<RuntimeConfig, std::string> ConfiguredForSelection(
    const RuntimeConfig& current,
    const SetupSelection& selection);

// managed_container_configuration_changed (setup.rs:493-506). The selection
// changes only the placement fields and the data folder, so the image, name,
// ports, resources, gateway and keys always compare equal.
bool ManagedContainerConfigurationChanged(const RuntimeConfig& current,
                                          bool installed_by_desktop,
                                          const RuntimeConfig& next);

// What save_config would change in magician.toml for `next`: the three
// fields configured_for_selection sets. A None field is removed, as serde
// omits it.
std::vector<settings::SettingsFieldEdit> SetupConfigEdits(
    const RuntimeConfig& next);

// runtime_root_dir() (runtime_paths.rs:24-43): MAGICIAN_ROOT_DIR, then
// MAGICIAN_STORAGE_PATH, trimmed and non-empty; then the configured data
// folder, which Tauri mirrors into MAGICIAN_DESKTOP_RUNTIME_ROOT at launch
// (config.rs:748-759); then <home>/MagicianNotes, else `support_dir`.
base::FilePath RuntimeRootDir(
    base::FunctionRef<std::optional<std::string>(std::string_view)> get_env,
    const RuntimeConfig& config,
    const base::FilePath& home,
    const base::FilePath& support_dir);

// The data folder the native install uses (setup.rs:842-847): the selected
// one, else runtime_root_dir().
base::FilePath NativeRuntimeRoot(const RuntimeConfig& config,
                                 const base::FilePath& runtime_root_dir);

// The native option as placement_options reads it (setup.rs:81-98).
struct NativeOption {
  bool available = false;
  std::optional<std::string> reason;
};

// get_setup_options' SetupOptions (setup.rs:271-283).
base::DictValue SetupOptionsValue(const RuntimeConfig& config,
                                  bool installed_by_desktop,
                                  const base::FilePath& data_root,
                                  const NativeOption& native);

// SetupStep (setup.rs:508-523), without Failed.
enum class SetupStep {
  kCheckingPrerequisites,
  kAwaitingConsent,
  kInstallingPrerequisites,
  kInstallingRuntime,
  kInstallingBackend,
  kPullingImage,
  kCreatingDataDirs,
  kStartingContainer,
  kRegisteringService,
  kWaitingForHealth,
  kReady,
};

inline constexpr char kSetupProgressEvent[] = "setup-progress";
inline constexpr char kSetupConsentEvent[] = "setup-consent-needed";

// SetupProgress (setup.rs:525-531) as serde writes it.
base::DictValue SetupProgressValue(SetupStep step,
                                   double progress,
                                   std::string_view message);
// Failed(error), at progress 0 with the error as message, as every
// `emit_progress(SetupStep::Failed(error.clone()), 0.0, error)` sends it.
base::DictValue SetupFailedValue(std::string_view error);

// InstallPlan (setup.rs:533-557).
struct HostPrerequisitePlanItem {
  std::string id;
  std::string label;
  bool installed = false;
};
struct InstallPlan {
  bool needs_homebrew = false;
  std::string runtime_name;
  bool needs_runtime_install = false;
  std::vector<HostPrerequisitePlanItem> host_prerequisites;
  bool replaces_existing_container = false;
  std::vector<std::string> summary;
};
base::DictValue InstallPlanValue(const InstallPlan& plan);

// check_and_request_consent's summary (setup.rs:773-800).
std::vector<std::string> ContainerConsentSummary(
    const std::vector<HostPrerequisitePlanItem>& prerequisites,
    std::string_view runtime_name,
    bool needs_runtime_install,
    bool needs_image_pull,
    bool replace_existing_container);

// The native branch's summary (setup.rs:378-415).
std::vector<std::string> NativeConsentSummary(
    std::string_view version,
    std::string_view source_display,
    bool from_checkout,
    const std::vector<HostPrerequisitePlanItem>& prerequisites,
    bool replacing,
    const base::FilePath& runtime_root);

// SetupStartResult (setup.rs:57-67). `plan` may be null.
base::DictValue SetupStartValue(std::string_view next_action,
                                const InstallPlan* plan,
                                bool replace_existing_container,
                                std::string_view message);

// The texts apply_setup_selection answers with (setup.rs:357,431,448,453-463).
inline constexpr char kContainerReviewMessage[] =
    "Review what Magican Desktop will install.";
inline constexpr char kNativeReviewMessage[] =
    "Review the native backend installation.";
inline constexpr char kLocalConnectedMessage[] =
    "Connected to the local Magician backend.";
inline constexpr char kRemoteEnrollMessage[] =
    "Server reached through Cloudflare Access. Enroll this desktop from the "
    "authenticated server page, then sign in.";
inline constexpr char kRemoteVerifiedMessage[] =
    "Server verified. Sign in, then enroll Desktop Edge from Devices.";

// cloudflare_access_location (setup.rs:1319-1332): a 3xx whose Location is
// an https URL on cloudflareaccess.com or one of its subdomains.
bool IsCloudflareAccessLocation(int status,
                                std::optional<std::string_view> location);

// The magicutor health URL execute_native_setup waits on, fixed at :3003
// whatever the configured port (setup.rs:916).
inline constexpr char kNativeMagicutorHealthUrl[] =
    "http://127.0.0.1:3003/health";

// Managed-container setup (pull, create, keyring) is not ported yet, so the
// option is shown unavailable and apply and approve refuse it before any
// change (slice 2 open point 1; slice 3 r1 m1, r2 n1).
inline constexpr char kContainerSetupUnavailable[] =
    "Container setup is not available in Magican Browser yet";

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_PLAN_H_
