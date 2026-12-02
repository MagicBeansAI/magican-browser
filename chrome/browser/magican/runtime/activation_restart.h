// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_ACTIVATION_RESTART_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_ACTIVATION_RESTART_H_

#include <sys/types.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/runtime/container_runtime.h"
#include "chrome/browser/magican/runtime/launch_agent_mac.h"
#include "chrome/browser/magican/runtime/runtime_status.h"

// The restart half of Tauri's activate_onboarding
// (onboarding/bootstrap.rs:264-301), P2-02 slice 4. Its first half (the
// engine GET with the desktop session, the authority checks and the
// onboarding checkpoint) is not ported: the browser has no in-process
// authenticated engine request yet (impl-C2-p2-02-s4.md).
namespace magican::runtime {

// managed_backend (bootstrap.rs:81-103). Any engine override, even another
// loopback port, means this app does not own that server. The config's
// manage_runtime_stack picks the container before the native install, as
// Tauri does; the MAGICIAN_DESKTOP_MANAGE_RUNTIME override is not read here.
enum class ManagedBackend { kNone, kNative, kContainer };
ManagedBackend ManagedBackendFor(const RuntimeConfig& config,
                                 bool native_installed);

// activate_onboarding's refusals (bootstrap.rs:279,295).
inline constexpr char kActivationNotManaged[] =
    "This Desktop does not manage the selected server. Restart it using its "
    "service manager, then choose Check again.";
inline constexpr char kActivationNoContainerRuntime[] =
    "The managed container runtime is unavailable";

// Whether Tauri would hold a container runtime: it picks one at launch only
// after the first run (magician.toml exists), for a local engine whose
// stack it manages, the environment override included (main.rs:860-890,
// 984-993): RuntimeStackManaged.
bool HasContainerRuntime(const RuntimeConfig& config,
                         bool config_file_exists,
                         std::optional<bool> env_manage);

// The restart (bootstrap.rs:280-300): native runs ensure_service_started
// then restart_service; container runs restart_existing (RestartContainer
// on `config`'s container, with the port pre-flight before its start),
// which never creates a container. `container` is null when there is no
// container runtime. Blocking.
base::expected<void, std::string> RestartForActivation(
    ManagedBackend backend,
    LaunchctlRunner& launchctl,
    uid_t uid,
    const base::FilePath& plist,
    ContainerCli* container,
    const RuntimeConfig& config,
    PortOps& ports);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_ACTIVATION_RESTART_H_
