// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_COMMANDS_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_COMMANDS_H_

#include <array>
#include <optional>
#include <string_view>

#include "base/containers/span.h"
#include "base/functional/function_ref.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/app_update.h"
#include "chrome/browser/magican/runtime/setup_plan.h"

namespace magican::runtime {

// The Tauri commands this lane has ported, by their `invoke` names
// (commands.rs:192,293,298,303,1143,1502,1530,1545,1569,1623,1634;
// setup.rs:242,272,311; onboarding/bootstrap.rs:264; env_file.rs:58,78).
// env_file.rs:64's reveal_environment_value is not ported: it answers a
// value whole, provider keys included (env_file.h). recreate_loopback is
// the browser's own (C1, 2 Dec 20:50): "Recreate on this Mac only
// (loopback)", setup's explicit replacement of a managed container
// published on every interface.
enum class LifecycleCommand {
  kGetStatus,
  kStartContainer,
  kStopContainer,
  kRestartContainer,
  kCheckPorts,
  kFreePorts,
  kGetSetupOptions,
  kApplySetupSelection,
  kApproveSetup,
  kFinishSetup,
  kActivateOnboarding,
  kCheckForUpdates,
  kPerformAppUpdate,
  kRestartWithNewConfig,
  kRecreateLoopback,
  kUninstall,
  // uninstall's data-folder review (commands.rs:1545-1547): the folders a
  // data-removing uninstall would delete, for the user to approve.
  kGetUninstallDataPaths,
  kGetEnvironmentSnapshot,
  kSaveEnvironmentValue,
  // perform_update {updateType} (commands.rs:1530-1537): the managed
  // backend's image (R1 design, section 4), then with "all" the app.
  kPerformUpdate,
};

// perform_update's `update_type` (commands.rs:1531-1536).
enum class UpdateType {
  // "container": the managed backend's image.
  kContainer,
  // "app": the app update, which is slice 6 of the R1 design.
  kApp,
  // "all": the image first, then the app.
  kAll,
};

// perform_update's argument, as Tauri renames a page's camelCase key to its
// snake_case parameter: {"updateType": "container" | "app" | "all"}. `app`
// and `all` also carry the verified offer (ParseAppUpdateOfferArgs). Tauri
// answers "Unknown update type" for another word at run time; here only
// those three are valid, so nothing else spends the click. nullopt for
// anything else.
std::optional<UpdateType> ParseUpdateTypeArgs(const base::Value* args);

// The release Install or Restart showed. perform_app_update sends exactly
// version, url, size and sha256. perform_update's app and all add
// updateType. nullopt unless those four fields are the shape the page
// shows, so a missing offer does not spend the click.
std::optional<AppUpdateOfferMatch> ParseAppUpdateOfferArgs(
    const base::Value* args);

std::optional<LifecycleCommand> LifecycleCommandFromName(std::string_view name);

// Whether `command` needs a transient user activation in the page: C1's Q7
// list (approve_setup, install, uninstall, free_ports,
// restart_with_new_config) and every other command that changes state (C1,
// 2 Dec 05:30, on X1 r1 I4). Of the ported commands free_ports,
// approve_setup, apply_setup_selection, which saves the placement or starts
// the install plan, start/stop/restart_container, activate_onboarding,
// restart_with_new_config, recreate_loopback, uninstall,
// save_environment_value and finish_setup, which opens a foreground tab,
// are gated. So is perform_update, which replaces the backend's image.
// The runtime-lifecycle owner marker (D2, D3) is checked separately, by the
// service, for every command that changes state.
bool NeedsUserActivation(LifecycleCommand command);

// Settings' free-ports-then-start (Settings.svelte:1251-1260): one click
// runs free_ports, which spends it, then start_container after an await,
// with no click left. A free_ports that spent a click and freed every port
// grants its page one start_container without a new activation, for
// kStartContinuationWindow after it answers (X1 r1 I4). Any other
// state-changing or unknown invoke clears the grant, and so does one that
// comes before free_ports answers; read-only ones (get_status, check_ports,
// get_setup_options, check_for_updates, get_environment_snapshot,
// get_uninstall_data_paths) leave it alone. The start spends it. One per
// page handler.
inline constexpr base::TimeDelta kStartContinuationWindow = base::Seconds(10);

class StartContinuation {
 public:
  StartContinuation();
  StartContinuation(const StartContinuation&) = delete;
  StartContinuation& operator=(const StartContinuation&) = delete;
  ~StartContinuation();

  // Every invoke, first, with its command or nullopt for an unknown name.
  // True, once, for start_container while a grant is open. Every call but a
  // read-only one clears the grant and any free_ports still to answer.
  bool Take(std::optional<LifecycleCommand> command, base::TimeTicks now);

  // A free_ports was admitted, spending a click.
  void ExpectFreePortsAnswer();

  // free_ports answered. Grants when no other invoke came since it was
  // admitted and it freed every port, as Settings then starts.
  void OnFreePortsAnswered(bool freed_every_port, base::TimeTicks now);

  // Navigation or reload.
  void Clear();

 private:
  bool awaiting_free_ports_ = false;
  std::optional<base::TimeTicks> granted_at_;
};

// The pages' allowlists (P4-setup-split; C2 review I-1). Each flow has its
// own WebUI host and controller (setup_ui.h, settings_ui.h), so its own
// list: a URL fragment cannot carry an allowlist. The permission checklist,
// chrome://magican-setup, has none.
//
// chrome://magican-run, "Run Magician on this Mac": the runtime commands,
// the setup commands Setup.svelte and App.svelte call (Setup.svelte:137,
// 185,243; App.svelte:95) for the server placements, and
// BootstrapSetup.svelte's activate_onboarding (:59). Settings'
// check_for_updates and its Environment card's get_environment_snapshot and
// save_environment_value (Settings.svelte:659,710,1069,1171,1190,1217) wait
// here until a page mounts their callers. restart_with_new_config and
// uninstall waited the same way (P2-02 slices 5 and 6); they are on This
// Mac's list below, their only caller. recreate_loopback sits next to
// restart_with_new_config (C1, 2 Dec 20:50); the page offers it only for a
// container get_status reports exposed_on_network, and the browser checks
// that again under the lease (RecreateLoopbackRefusal). check_for_updates
// reads. perform_update and perform_app_update are This Mac's only: Run
// does not install.
inline constexpr std::array<LifecycleCommand, 15> kRunPageCommands = {
    LifecycleCommand::kGetStatus,
    LifecycleCommand::kStartContainer,
    LifecycleCommand::kStopContainer,
    LifecycleCommand::kRestartContainer,
    LifecycleCommand::kCheckPorts,
    LifecycleCommand::kFreePorts,
    LifecycleCommand::kGetSetupOptions,
    LifecycleCommand::kApplySetupSelection,
    LifecycleCommand::kApproveSetup,
    LifecycleCommand::kFinishSetup,
    LifecycleCommand::kActivateOnboarding,
    LifecycleCommand::kCheckForUpdates,
    LifecycleCommand::kRecreateLoopback,
    LifecycleCommand::kGetEnvironmentSnapshot,
    LifecycleCommand::kSaveEnvironmentValue,
};

// chrome://magican-settings/, This Mac: the runtime management its Settings
// had, which no page had mounted (parity lane D, D2). get_status reads this
// Mac's runtime; stop_container and restart_container (Settings.svelte:684-
// 705); restart_with_new_config, which saves the config it is sent and then
// restarts the native backend or recreates the managed container (:653-665);
// uninstall, with get_uninstall_data_paths for the review the user approves
// before typing DELETE (:1309-1358; uninstall_runner.h); perform_update and
// perform_app_update, the only page that may apply an update (R1 design,
// sections 4 and 6). perform_app_update carries the verified offer the
// Updates card showed. Never start_container, check_ports or free_ports: a
// start, with its port check, is Run Magican on this Mac's. The page offers
// no setup placement, and reaches the handler on its own message
// (lifecycle_message_handler.h).
inline constexpr std::array<LifecycleCommand, 9> kThisMacCommands = {
    LifecycleCommand::kGetStatus,
    LifecycleCommand::kStopContainer,
    LifecycleCommand::kRestartContainer,
    LifecycleCommand::kRestartWithNewConfig,
    LifecycleCommand::kUninstall,
    LifecycleCommand::kGetUninstallDataPaths,
    LifecycleCommand::kCheckForUpdates,
    LifecycleCommand::kPerformAppUpdate,
    LifecycleCommand::kPerformUpdate,
};

inline constexpr std::array<SetupPlacement, 0> kNoPlacements = {};

// chrome://magican-connect, "Connect to a Magician": only what pointing
// this Mac at a server needs. get_status reads this Mac's own server for
// the "This Mac's local server" choice; apply_setup_selection takes the
// connect placements only (kConnectPlacements); finish_setup hands off to
// the server's /setup. Never a mutation of the local runtime, never the
// environment editor. open_remote_enrollment_page and enroll_edge_client
// are not ported: Edge enrollment goes through EdgeService (P4-edge-pipe).
inline constexpr std::array<LifecycleCommand, 4> kConnectPageCommands = {
    LifecycleCommand::kGetStatus,
    LifecycleCommand::kGetSetupOptions,
    LifecycleCommand::kApplySetupSelection,
    LifecycleCommand::kFinishSetup,
};

enum class InvokeRefusal {
  // Unknown, or not on this page's allowlist. One answer for both.
  kNotAvailable,
  kBadArguments,
  kNeedsUserActivation,
};

// Error text for the page. It never repeats the command or its arguments.
std::string_view InvokeRefusalText(InvokeRefusal refusal);

// `placements` are the setup placements the page offers (kRunPlacements or
// kConnectPlacements, setup_plan.h; kNoPlacements on This Mac):
// apply_setup_selection and approve_setup naming any other are refused as
// kBadArguments, before any click is spent.
// `args` is the optional third element of the invoke message. free_ports
// takes exactly {"ports": [...]} (ParseFreePortsArgs), the setup commands
// their screens' arguments (setup_plan.h), restart_with_new_config
// {"config": {...}} (desktop_config.h), uninstall {"mode": "..."} with, for
// a mode that removes data, `confirmation` and `approvedDataPaths`
// (uninstall_plan.h), save_environment_value {"request": {...}}
// (env_file.h) and perform_update {"updateType": "..."} (ParseUpdateTypeArgs);
// every other command, recreate_loopback and
// get_uninstall_data_paths included, takes none, so only absent, null and
// an empty dictionary pass.
// `consume_activation` runs only for an allowed gated command with valid
// arguments, so one click cannot be spent on a refused command.
// `continuation` sees every invoke (StartContinuation::Take); a
// start_container it admits needs no click. An admitted free_ports is
// expected to answer to it.
base::expected<LifecycleCommand, InvokeRefusal> DecideInvoke(
    std::string_view name,
    const base::Value* args,
    base::span<const LifecycleCommand> allowed,
    base::span<const SetupPlacement> placements,
    base::FunctionRef<bool()> consume_activation,
    StartContinuation& continuation,
    base::TimeTicks now);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_COMMANDS_H_
