// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/launch_agent_mac.h"

#include <string>
#include <string_view>
#include <vector>

#include "base/command_line.h"
#include "base/process/launch.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/threading/scoped_blocking_call.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"

namespace magican::runtime {
namespace {

constexpr char kNotLoaded[] = "Could not find service";
constexpr char kUnknownError[] = "unknown operating-system error";

// The first non-empty line, trimmed. Empty when there is none.
std::string_view FirstLine(std::string_view output) {
  const std::vector<std::string_view> lines = base::SplitStringPiece(
      output, "\r\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
  return lines.empty() ? std::string_view() : lines.front();
}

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
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  // Never CommandLine(argv): that parses `-k` and friends as switches.
  base::CommandLine command{base::FilePath(kLaunchctlPath)};
  for (const std::string& arg : args) {
    command.AppendArg(arg);
  }
  LaunchctlResult result;
  result.success = base::GetAppOutputAndError(command, &result.output);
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
