// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_RUNNER_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_RUNNER_H_

#include <optional>
#include <string>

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

// The browser does not create, recreate or install a managed container yet
// (slice 2 open point 1), so approval of that placement stops before any
// change, where Tauri saves the selection and runs execute_setup.
inline constexpr char kContainerInstallNotSupported[] =
    "Installing the managed container is not supported by the browser yet";

// finish_setup with capabilitiesCompleted runs complete_onboarding
// (setup.rs:247-257, onboarding.rs:1056-1081), which reads the engine's
// onboarding authority, catalog and bootstrap state through the desktop
// session. The browser reads none of those yet, so it refuses rather than
// mark onboarding complete unchecked. Without the flag finish_setup only
// closes the page.
inline constexpr char kOnboardingCompletionNotSupported[] =
    "Finishing onboarding is not available in Magican Browser yet. Finish "
    "it in Magican Desktop.";

// get_setup_options (setup.rs:271-283).
base::Value ReadSetupOptions();

// apply_setup_selection's first half (setup.rs:310-433). The managed
// container and native placements answer here, after setup-consent-needed.
// The existing local and remote placements answer after a health wait and
// FinishConnectSetup.
struct ApplyStart {
  std::optional<SetupResult> result;
  // For the health wait.
  SetupPlacement placement = SetupPlacement::kExistingLocal;
  RuntimeConfig config;
  GURL health_url;
  // What the consent step found installed; approve_setup records it.
  std::optional<PreExistingState> pre_existing;
};
ApplyStart StartApplySetup(const SetupSelection& selection,
                           const SetupEmitter& emit);

// The existing local and remote placements after their health wait
// (setup.rs:434-478): save the selection, then Ready.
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
struct ApproveStart {
  // Set when approval ends here.
  std::optional<std::string> error;
  NativeInstall install;
};
ApproveStart StartApproveSetup(const ApproveSetupArgs& args,
                               const SetupEmitter& emit);

// execute_native_setup after the health waits (setup.rs:921-977): the
// source verifier, the install manifest, then Ready.
SetupResult FinishNativeSetup(const NativeInstall& install,
                              const PreExistingState& pre_existing,
                              const SetupEmitter& emit);

// Tells the page Failed(error), as every failing install step does.
void EmitSetupFailed(const SetupEmitter& emit, const std::string& error);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_RUNNER_H_
