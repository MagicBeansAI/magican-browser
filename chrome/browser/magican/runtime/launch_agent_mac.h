// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_LAUNCH_AGENT_MAC_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_LAUNCH_AGENT_MAC_H_

#include <sys/types.h>

#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/types/expected.h"

namespace magican::runtime {

// Tauri runs `launchctl` from PATH. The browser runs the system binary.
inline constexpr char kLaunchctlPath[] = "/bin/launchctl";

// gui/<uid> and gui/<uid>/<label> (native_runtime.rs:808-809).
std::string GuiDomain(uid_t uid);
std::string ServiceTarget(uid_t uid);

// launchctl argv after the program name.
std::vector<std::string> EnableArgs(uid_t uid);
std::vector<std::string> DisableArgs(uid_t uid);
std::vector<std::string> BootoutArgs(uid_t uid);
std::vector<std::string> BootstrapArgs(uid_t uid, const base::FilePath& plist);
std::vector<std::string> KickstartArgs(uid_t uid, bool kill_running);

struct LaunchctlResult {
  // Exit status zero.
  bool success = false;
  // stderr, a newline, then stdout, so the first line is the one Tauri shows.
  // Never logged or returned whole.
  std::string output;
};

// Runs one launchctl command. Blocking; needs MayBlock and base sync
// primitives.
class LaunchctlRunner {
 public:
  virtual ~LaunchctlRunner() = default;
  virtual LaunchctlResult Run(const std::vector<std::string>& args) = 0;
};

// The real runner: kLaunchctlPath with each argument added by AppendArg,
// killed after a minute (Tauri waits forever; self r2 m3).
class SystemLaunchctlRunner : public LaunchctlRunner {
 public:
  LaunchctlResult Run(const std::vector<std::string>& args) override;
};

// command_success's error text (native_runtime.rs:1525-1544):
// "Could not <purpose>: <first non-empty output line>".
std::string CommandFailure(std::string_view purpose,
                           const LaunchctlResult& result);

using LaunchAgentResult = base::expected<void, std::string>;

// ensure_service_started (native_runtime.rs:1180-1212): enable, kickstart,
// and when the kickstart fails, bootstrap the plist and kickstart again.
// `plist` empty means the home directory is unknown.
LaunchAgentResult EnsureServiceStarted(LaunchctlRunner& runner,
                                       uid_t uid,
                                       const base::FilePath& plist);

// restart_service (native_runtime.rs:1266-1275): kickstart -k.
LaunchAgentResult RestartService(LaunchctlRunner& runner, uid_t uid);

// stop_service (native_runtime.rs:1291-1313): disable (result ignored), then
// bootout, which may report that the service is not loaded.
LaunchAgentResult StopService(LaunchctlRunner& runner, uid_t uid);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_LAUNCH_AGENT_MAC_H_
