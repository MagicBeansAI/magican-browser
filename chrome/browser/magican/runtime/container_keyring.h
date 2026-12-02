// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_KEYRING_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_KEYRING_H_

#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/runtime/container_runtime.h"
#include "chrome/browser/magican/runtime/tool_runner.h"

// keyring::prepare on macOS (container/keyring.rs:13-112): the managed
// container's private credential custody, by Tauri's embedded provisioner
// (container_keyring_script.h). Only paths and launch arguments come back;
// no credential byte is returned or put in the container's environment.
namespace magican::runtime {

// The provisioner's --runtime (docker.rs:192, apple.rs:262).
std::string_view KeyringRuntimeName(ContainerTool tool);

// prepare_unix's argv after `python3` (keyring.rs:66-74): -c, the script,
// --data-dir, --runtime, --engine, --container, --image. Tauri adds
// --pairing-anchor-account on macOS (:75-93), which only the Keychain
// migration reads; the browser never migrates, so it is left out. No
// --custody-home, as in Tauri: the script's default is
// MAGICIAN_CONTAINER_KEYRING_HOME, else ~/.magician-container-keyrings.
std::vector<std::string> KeyringProvisionerArgs(ContainerTool tool,
                                                const base::FilePath& engine,
                                                const base::FilePath& data_dir,
                                                std::string_view container,
                                                std::string_view image);

// Tauri's limit (keyring.rs:97). The provisioner's own `docker run` checks
// run in its process group, which the watchdog kills with it.
inline constexpr base::TimeDelta kKeyringTimeout = base::Seconds(150);

// Tauri's texts (keyring.rs:97-111).
inline constexpr char kKeyringTimedOut[] =
    "Container keyring preflight timed out; existing container was not "
    "changed";
inline constexpr char kKeyringNeedsPython[] =
    "Container keyring provisioning requires Python 3 on the desktop host";
inline constexpr char kKeyringBadPlan[] =
    "Invalid container keyring provisioning response";
// Added to the provisioner's refusal of a data folder whose keys are still
// in the macOS Keychain: the browser's copy never migrates them.
inline constexpr char kKeyringNeedsDesktopMigration[] =
    "Magican Browser does not read the macOS Keychain. Create the container "
    "once with Magican Desktop, which migrates this data folder's keys, then "
    "retry.";

// One provisioner run as prepare_unix reads it: the plan's launch_args on
// success, else Tauri's error. A failure is the first stderr line when it is
// the provisioner's own "Container keyring provisioning failed: " line,
// which it keeps credential-free (prepare-container-keyring.py:501-504).
// Any other line, such as an uncaught exception's, may come from a run that
// inspected the old container's environment, so it becomes the fixed
// "Container keyring provisioning failed (exit N)" (X1 r2 I1).
base::expected<std::vector<std::string>, std::string> KeyringPlanFrom(
    const ToolResult& result);

// Creates `data_dir`, then runs the provisioner with the first python3 on
// PATH for `engine` (the container CLI the create uses). Blocking.
base::expected<std::vector<std::string>, std::string> PrepareContainerKeyring(
    ContainerTool tool,
    const base::FilePath& engine,
    const base::FilePath& data_dir,
    std::string_view container,
    std::string_view image);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_KEYRING_H_
