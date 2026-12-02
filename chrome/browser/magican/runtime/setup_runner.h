// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_RUNNER_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_RUNNER_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/runtime/setup_plan.h"
#include "chrome/browser/magican/runtime/setup_records.h"
#include "url/gurl.h"

// The blocking steps of Tauri's setup commands, run on the lifecycle
// sequence (P2-02 slice 3). The health waits between them run on the UI
// thread (setup_health_wait.h). Every function here blocks.
namespace magican::runtime {

// Tells the invoking page one Tauri event: setup-progress or
// setup-consent-needed. Safe to run on the lifecycle sequence.
using SetupEmitter =
    base::RepeatingCallback<void(std::string event, base::Value payload)>;

using SetupResult = base::expected<base::Value, std::string>;

// finish_setup with capabilitiesCompleted runs complete_onboarding
// (setup.rs:247-257, onboarding.rs:1056-1081), which reads the engine's
// onboarding authority, catalog and bootstrap state through the desktop
// session. The browser reads none of those yet, so it refuses rather than
// mark onboarding complete unchecked. Without the flag finish_setup only
// closes the page.
inline constexpr char kOnboardingCompletionNotSupported[] =
    "Finishing onboarding is not available in Magican Browser yet. Finish "
    "it in Magican Desktop.";

// approve_setup's Failed text when the selection's one save, at the end,
// fails after the container or the native service already started with the
// selection (self txn r1 m1): an I/O error, a magician.toml changed
// meanwhile into one the writer refuses, or a lost owner. Fixed, with
// nothing of the save's error, which may name a path.
inline constexpr char kSetupSaveFailedText[] =
    "Magician started, but the new settings could not be saved. Setup will "
    "use the previous settings next time; run setup again to save them.";

// get_setup_options (setup.rs:271-283).
base::Value ReadSetupOptions();

// apply_setup_selection's first half (setup.rs:310-433). The native and
// managed container placements answer here, after setup-consent-needed
// (setup.rs:332-359,711-815). The existing local and remote placements
// answer after a health wait and FinishConnectSetup.
struct ApplyStart {
  std::optional<SetupResult> result;
  // For the health wait.
  SetupPlacement placement = SetupPlacement::kExistingLocal;
  RuntimeConfig config;
  GURL health_url;
  // What the consent step found installed; approve_setup records it.
  std::optional<PreExistingState> pre_existing;
};
// A selection that shares Magician on the network (expose_lan) is refused
// unless the managed container runs and `broker`'s owner read succeeds
// (LanOwnerRefusal); `broker` runs only for such a selection.
ApplyStart StartApplySetup(const SetupSelection& selection,
                           const SetupEmitter& emit,
                           const CredentialBroker& broker);

// The existing local and remote placements after their health wait
// (setup.rs:434-478): save the selection, then Ready. The save is the only
// write and the last step that can refuse; its refusals come before
// magician.toml is written.
SetupResult FinishConnectSetup(SetupPlacement placement,
                               const RuntimeConfig& config,
                               bool access_enrollment_required,
                               const SetupEmitter& emit);

// approve_setup (commands.rs:1569-1620) and execute_native_setup
// (setup.rs:820-920) up to the health waits.
struct NativeInstall {
  bool from_source = false;
  std::string package_version;
  base::FilePath prefix;
  base::FilePath runtime_root;
  GURL engine_health_url;
};
// execute_setup (setup.rs:981-1260) for the managed container, up to its
// health wait (P2-02 slice 4b).
struct ContainerInstall {
  ContainerInstall();
  ContainerInstall(const ContainerInstall&);
  ContainerInstall(ContainerInstall&&);
  ContainerInstall& operator=(const ContainerInstall&);
  ContainerInstall& operator=(ContainerInstall&&);
  ~ContainerInstall();

  // runtime.name(): "Docker" or "Apple Container".
  std::string runtime_name;
  std::string image;
  std::string name;
  base::FilePath data_dir;
  GURL engine_health_url;
};
struct ApproveStart {
  ApproveStart();
  ApproveStart(ApproveStart&&);
  ApproveStart& operator=(ApproveStart&&);
  ~ApproveStart();

  // Set when approval ends here.
  std::optional<std::string> error;
  NativeInstall install;
  // Set for the managed container: the health wait, then
  // FinishContainerSetup.
  std::optional<ContainerInstall> container;
};
// The selection is saved (magician.toml, then onboarding.json) once, as the
// last step that can refuse, before the health waits: a refusal or failure
// before it leaves both files as they were (C1, 3 Dec 05:40).
// The same LAN gate as StartApplySetup, again at approval.
ApproveStart StartApproveSetup(const ApproveSetupArgs& args,
                               const SetupEmitter& emit,
                               const CredentialBroker& broker);

// execute_native_setup after the health waits (setup.rs:921-977): the
// source verifier, the install manifest, then Ready.
SetupResult FinishNativeSetup(const NativeInstall& install,
                              const PreExistingState& pre_existing,
                              const SetupEmitter& emit);

// execute_setup after its health wait (setup.rs:1210-1260): the install
// manifest, whose failure Tauri only logs, then Ready.
SetupResult FinishContainerSetup(const ContainerInstall& install,
                                 const PreExistingState& pre_existing,
                                 const SetupEmitter& emit);

// After an uninstall removed the managed container: magician.toml's
// network.expose_lan goes back to off (C2 swap r1 I-2), so a later install
// or start never creates a container shared on the network before an owner
// exists. Nothing to do when it is already off. Blocking.
base::expected<void, std::string> ClearSavedLanOptIn();

// Tells the page Failed(error), as every failing install step does.
void EmitSetupFailed(const SetupEmitter& emit, const std::string& error);
// Failed(error) with Tauri's longer message for that step.
void EmitSetupFailed(const SetupEmitter& emit,
                     const std::string& error,
                     std::string_view message);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_RUNNER_H_
