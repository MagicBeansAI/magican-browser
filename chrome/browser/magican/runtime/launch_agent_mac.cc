// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/launch_agent_mac.h"

#include <string>
#include <string_view>
#include <vector>

#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/time/time.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/tool_runner.h"

namespace magican::runtime {
namespace {

constexpr char kNotLoaded[] = "Could not find service";
constexpr char kUnknownError[] = "unknown operating-system error";
constexpr char kTimedOut[] = "launchctl timed out after 60 seconds";

// Tauri has no limit. bootout and kickstart -k wait at most the agent's
// ExitTimeOut (20 s by default), so a minute is only ever a hang.
constexpr base::TimeDelta kLaunchctlTimeout = base::Seconds(60);

}  // namespace

std::string GuiDomain(uid_t uid) {
  return base::StrCat({"gui/", base::NumberToString(uid)});
}

std::string ServiceTarget(uid_t uid) {
  return base::StrCat({GuiDomain(uid), "/", kLaunchAgentLabel});
}

std::vector<std::string> EnableArgs(uid_t uid) {
  return {"enable", ServiceTarget(uid)};
}

std::vector<std::string> DisableArgs(uid_t uid) {
  return {"disable", ServiceTarget(uid)};
}

std::vector<std::string> BootoutArgs(uid_t uid) {
  return {"bootout", ServiceTarget(uid)};
}

std::vector<std::string> BootstrapArgs(uid_t uid, const base::FilePath& plist) {
  return {"bootstrap", GuiDomain(uid), plist.value()};
}

std::vector<std::string> KickstartArgs(uid_t uid, bool kill_running) {
  if (kill_running) {
    return {"kickstart", "-k", ServiceTarget(uid)};
  }
  return {"kickstart", ServiceTarget(uid)};
}

LaunchctlResult SystemLaunchctlRunner::Run(
    const std::vector<std::string>& args) {
  const ToolResult run =
      RunTool(base::FilePath(kLaunchctlPath), args, kLaunchctlTimeout);
  LaunchctlResult result;
  result.success = run.success();
  if (run.timed_out) {
    result.output = kTimedOut;
    return result;
  }
  // stderr first, as command_success reads it (native_runtime.rs:1525-1544).
  result.output = base::StrCat({run.err, "\n", run.out});
  return result;
}

std::string CommandFailure(std::string_view purpose,
                           const LaunchctlResult& result) {
  std::string_view detail = FirstLine(result.output);
  if (detail.empty()) {
    detail = kUnknownError;
  }
  return base::StrCat({"Could not ", purpose, ": ", detail});
}

LaunchAgentResult EnsureServiceStarted(LaunchctlRunner& runner,
                                       uid_t uid,
                                       const base::FilePath& plist) {
  const LaunchctlResult enabled = runner.Run(EnableArgs(uid));
  if (!enabled.success) {
    return base::unexpected(
        CommandFailure("enable the installed Magician backend", enabled));
  }
  if (runner.Run(KickstartArgs(uid, /*kill_running=*/false)).success) {
    return base::ok();
  }
  if (plist.empty()) {
    return base::unexpected(
        std::string("Could not locate the home directory for LaunchAgents"));
  }
  const LaunchctlResult registered = runner.Run(BootstrapArgs(uid, plist));
  if (!registered.success) {
    return base::unexpected(
        CommandFailure("register the installed Magician backend", registered));
  }
  const LaunchctlResult started =
      runner.Run(KickstartArgs(uid, /*kill_running=*/false));
  if (!started.success) {
    return base::unexpected(
        CommandFailure("start the installed Magician backend", started));
  }
  return base::ok();
}

LaunchAgentResult RestartService(LaunchctlRunner& runner, uid_t uid) {
  const LaunchctlResult restarted =
      runner.Run(KickstartArgs(uid, /*kill_running=*/true));
  if (!restarted.success) {
    return base::unexpected(
        CommandFailure("restart the native Magician backend", restarted));
  }
  return base::ok();
}

LaunchAgentResult StopService(LaunchctlRunner& runner, uid_t uid) {
  runner.Run(DisableArgs(uid));
  const LaunchctlResult stopped = runner.Run(BootoutArgs(uid));
  if (stopped.success || stopped.output.find(kNotLoaded) != std::string::npos) {
    return base::ok();
  }
  // Tauri returns the whole trimmed stderr. Only its first line leaves here.
  return base::unexpected(
      base::StrCat({"Could not stop the native Magician backend: ",
                    FirstLine(stopped.output)}));
}

}  // namespace magican::runtime
