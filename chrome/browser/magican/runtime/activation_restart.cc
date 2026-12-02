// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/activation_restart.h"

#include "base/notreached.h"

namespace magican::runtime {

ManagedBackend ManagedBackendFor(const RuntimeConfig& config,
                                 bool native_installed) {
  // RuntimeConfig keeps engine_base_url trimmed; empty is None.
  if (!config.engine_base_url.empty()) {
    return ManagedBackend::kNone;
  }
  if (config.manage_runtime_stack) {
    return ManagedBackend::kContainer;
  }
  return native_installed ? ManagedBackend::kNative : ManagedBackend::kNone;
}

bool HasContainerRuntime(const RuntimeConfig& config,
                         bool config_file_exists,
                         std::optional<bool> env_manage) {
  return config_file_exists && RuntimeStackManaged(config, env_manage);
}

base::expected<void, std::string> RestartForActivation(
    ManagedBackend backend,
    LaunchctlRunner& launchctl,
    uid_t uid,
    const base::FilePath& plist,
    ContainerCli* container,
    const RuntimeConfig& config,
    PortOps& ports) {
  switch (backend) {
    case ManagedBackend::kNone:
      return base::unexpected(kActivationNotManaged);
    case ManagedBackend::kNative: {
      // Refresh the registration first; nothing is built or replaced.
      const LaunchAgentResult started =
          EnsureServiceStarted(launchctl, uid, plist);
      if (!started.has_value()) {
        return started;
      }
      return RestartService(launchctl, uid);
    }
    case ManagedBackend::kContainer:
      if (!container) {
        return base::unexpected(kActivationNoContainerRuntime);
      }
      return RestartContainer(*container, config, ports);
  }
  NOTREACHED();
}

}  // namespace magican::runtime
