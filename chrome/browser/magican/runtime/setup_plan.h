// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_PLAN_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_PLAN_H_

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "url/gurl.h"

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

// SetupSelection (setup.rs:48-55), and the browser's LAN opt-in.
struct SetupSelection {
  SetupPlacement placement = SetupPlacement::kManagedContainer;
  std::optional<std::string> engine_url;
  std::optional<std::string> data_root;
  // "expose_lan" (P4-setup-split): share Magician's port on the network
  // (network.expose_lan). Absent or null is false. True only for the
  // managed container; the parsers refuse it for any other placement.
  bool expose_lan = false;
};

// The placements each setup page offers (P4-setup-split; C2 review I-1).
// "Run Magician on this Mac" sets this Mac up as the server; "Connect to a
// Magician" points this Mac at one.
inline constexpr std::array<SetupPlacement, 2> kRunPlacements = {
    SetupPlacement::kManagedContainer, SetupPlacement::kNativeInstall};
inline constexpr std::array<SetupPlacement, 2> kConnectPlacements = {
    SetupPlacement::kExistingLocal, SetupPlacement::kRemote};

// The invoke arguments, by Tauri's camelCase keys. Optional values may be
// absent or null. Unlike serde, any key the screens do not send is refused.
// The selection also takes "expose_lan" (SetupSelection).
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
// reads: the data folder, manage_runtime_stack and the engine origin. The
// LAN opt-in is kept only for the managed container; whether it may share
// that server identity is the runner's check (LanIdentityRefusal), which
// refuses rather than drops it (Opus r2 I-2).
base::expected<RuntimeConfig, std::string> ConfiguredForSelection(
    const RuntimeConfig& current,
    const SetupSelection& selection);

// managed_container_configuration_changed (setup.rs:493-506). The selection
// changes only the placement fields, the data folder and the LAN opt-in, so
// the image, name, ports, resources, gateway and keys always compare equal.
// A change of network.expose_lan needs the container recreated, so it
// counts (config to config, never against the container's record; C2
// review C-1).
bool ManagedContainerConfigurationChanged(const RuntimeConfig& current,
                                          bool installed_by_desktop,
                                          const RuntimeConfig& next);

// What save_config would change in magician.toml for `next`: the three
// fields configured_for_selection sets, and network.expose_lan. A None
// field is removed, as serde omits it; expose_lan is removed when false, so
// a file that never had it keeps not having it.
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
// Failed(error) with another message, as execute_setup's "Pull failed: …"
// (setup.rs:1073-1080).
base::DictValue SetupFailedValue(std::string_view error,
                                 std::string_view message);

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

// The consent summary's line for a change of the LAN opt-in
// (P4-setup-split), or nullopt when `current` and `next` agree:
//   "Magician will be reachable from other devices on your network on port
//   <n>."
//   "Magician will be reachable from this Mac only."
std::optional<std::string> LanConsentLine(const RuntimeConfig& current,
                                          const RuntimeConfig& next);

// The owner check before any LAN share (C1, 3 Dec, after C2's swap r1:
// defense in depth against a compromised setup page). The runtime asks the
// credential broker (credential_request.h HandleCredentialPayload, the one
// X1's Run setup surface uses) for the owner-only
// GET /api/magician/v2/server/settings on this Mac's server, with the
// stored signed-in engine session. Only a 2xx allows the share.
inline constexpr char kLanNeedsOwnerText[] =
    "Sign in as the owner to share Magician on your network.";
// The same refusal for a Settings save that would recreate a shared
// container (restart_with_new_config; C1, 3 Dec 04:05).
inline constexpr char kLanRestartNeedsOwnerText[] =
    "Sign in as the owner to keep sharing on your network, or turn off "
    "sharing to save.";

// One broker round trip: the request payload in, its JSON reply out, or
// nullopt when the broker could not run. Blocking.
using CredentialBroker =
    base::RepeatingCallback<std::optional<std::string>(std::string payload)>;

// The broker payload for the owner read on `config`'s server:
// {"op":"fetch","method":"GET","url":"<engine>/api/magician/v2/server/
// settings","origin":"<engine origin>","read_session":true}. The session is
// read by the broker; nothing secret is in the payload.
std::string LanOwnerReadPayload(const RuntimeConfig& config);

// Whether the broker's reply proves the installation owner:
// {"ok":true,"status":2xx,"body":"{...\"device_reach\":{...}...}"}.
// The server's GET admits any signed-in identity (require_owner, through
// plane_api::owner_identity), but puts `device_reach` in the body only for
// the installation owner's login session (server_settings_api.rs
// server_settings_get_handler: require_signed_in_owner, the first identity;
// Magician wt/p4-reach-server f79a888bf). So the 2xx alone proves a
// session, and the `device_reach` object proves the owner (C2 re-check
// N-3). A refusal, a 401/403, any other status, a body without that object
// or not JSON, an unparsable reply or none at all (no stored session, a
// broker that could not run) is not.
bool LanOwnerReadSucceeded(const std::optional<std::string>& reply);

// nullopt when `config`'s server answers the owner read, else
// `refusal_text`. Runs `broker` once. Blocking.
std::optional<std::string> LanOwnerRefusal(
    const RuntimeConfig& config,
    const CredentialBroker& broker,
    std::string_view refusal_text = kLanNeedsOwnerText);

// The data folder a config's server actually uses (RuntimeRootDir: the
// environment's override, then general.runtime_root, then the default
// ~/MagicianNotes), as the managed container mounts it at /data.
using DataFolderOf =
    base::FunctionRef<base::FilePath(const RuntimeConfig& config)>;

// Whether `next` runs the same server identity as `current`: the same
// effective data folder, which holds the server's identities. Effective,
// not the raw general.runtime_root: an empty root and the default folder
// written out are the same server (Opus r2 I-2). A change brings up a new,
// ownerless server, so sharing does not survive it (C1, 3 Dec, C2
// re-check N-1).
bool SameServerIdentity(const RuntimeConfig& current,
                        const RuntimeConfig& next,
                        DataFolderOf data_folder);

// A selection that asks to share (expose_lan) onto another server
// identity than the running one cannot be honored: refused with this text,
// never dropped silently (Opus r2 I-2). Moving the data folder goes with
// sharing off; share again on the new server after signing in to it.
inline constexpr char kLanNewDataFolderText[] =
    "Turn off sharing to move the data folder. Share the new server after "
    "you sign in to it.";

// nullopt when `next` does not share, or shares the same server identity
// as `current`; else kLanNewDataFolderText.
std::optional<std::string> LanIdentityRefusal(const RuntimeConfig& current,
                                              const RuntimeConfig& next,
                                              DataFolderOf data_folder);

// The LAN opt-in is offered only to change a managed container that is
// already installed and running, never on a first install (C2 review I-4):
// the server's first sign-in creates its owner account, so a container
// shared before then would let any device on the network claim it. The
// first install is always on this Mac only; the page offers sharing only
// after the owner has signed in.
inline constexpr char kLanNeedsInstalledServerText[] =
    "Install Magician on this Mac only first, then sign in, then share it "
    "on your network.";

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
// Vendor-neutral since P4-setup-split (C2 review M-6): the outer gate may be
// any access proxy, and pairing goes through EdgeService.
inline constexpr char kRemoteEnrollMessage[] =
    "This server is behind an access gate. Pair this Mac from the server's "
    "Devices page, then sign in.";
inline constexpr char kRemoteVerifiedMessage[] =
    "Server verified. Sign in, then enroll Desktop Edge from Devices.";

// cloudflare_access_location (setup.rs:1319-1332): a 3xx whose Location is
// an https URL on cloudflareaccess.com or one of its subdomains.
bool IsCloudflareAccessLocation(int status,
                                std::optional<std::string_view> location);

// Where finish_setup hands off (C1, 3 Dec 00:10, answer 2): the Magician
// UI's own /setup route on the configured server, which signs in on that
// server's origin and runs client onboarding from the server's client
// projection. The browser's setup page never holds the session.
// engine_url("/setup"): http://127.0.0.1:<port>/setup for this Mac's
// server, the HTTPS origin's /setup for another.
GURL SetupHandoffUrl(const RuntimeConfig& config);

// The magicutor health URL execute_native_setup waits on, fixed at :3003
// whatever the configured port (setup.rs:916).
inline constexpr char kNativeMagicutorHealthUrl[] =
    "http://127.0.0.1:3003/health";

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_PLAN_H_
