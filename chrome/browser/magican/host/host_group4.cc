// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_group4.h"

#include <poll.h>

#include <algorithm>
#include <string>
#include <utility>

#include "base/command_line.h"
#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"
#include "chrome/browser/magican/host/host_route_process.h"

namespace magican::host {
namespace {

constexpr std::string_view kAxPrefix = "/host/ax/";
constexpr char kDriverName[] = "cua-driver";
constexpr char kDriverApp[] = "/Applications/CuaDriver.app";
constexpr char kBundledDriver[] =
    "/Applications/CuaDriver.app/Contents/MacOS/cua-driver";
// Keep queue wait + startup + CLI below the gateway's 130-second response
// deadline. Start each execution budget after its preceding phase.
constexpr auto kAxLeaseWait = base::Seconds(40);
constexpr auto kAxStartupBudget = base::Seconds(25);

std::optional<base::FilePath> ExecutablePath(base::FilePath path) {
  if (path.empty()) {
    return std::nullopt;
  }
  if (!path.IsAbsolute()) {
    base::FilePath cwd;
    if (!base::GetCurrentDirectory(&cwd)) {
      return std::nullopt;
    }
    path = cwd.Append(path);
  }
  base::File::Info info;
  int permissions = 0;
  if (!base::GetFileInfo(path, &info) || info.is_directory ||
      !base::GetPosixFilePermissions(path, &permissions) ||
      (permissions & 0111) == 0) {
    return std::nullopt;
  }
  return path;
}

RouteReply Error(std::string_view message) {
  base::DictValue error;
  error.Set("ok", false);
  error.Set("error", message);
  return {500, "Internal Server Error", base::WriteJson(error).value_or("{}")};
}

std::string OutputText(const std::string& bytes) {
  return base::IsStringUTF8(bytes)
             ? bytes
             : base::UTF16ToUTF8(base::UTF8ToUTF16(bytes));
}

RouteReply AxReply(HostCommandResult result) {
  base::DictValue reply;
  reply.Set("ok", result.exit_code == 0);
  reply.Set("stdout", OutputText(result.stdout_text));
  reply.Set("stderr", OutputText(result.stderr_text));
  reply.Set("exit_code", result.exit_code);
  return RouteReply{.body = base::WriteJson(reply).value_or("{}")};
}

RouteReply DaemonStatus(bool running, bool starter) {
  base::DictValue status;
  status.Set("running", running);
  if (starter) {
    status.Set("started_or_already_running", running);
  }
  base::DictValue reply;
  reply.Set("ok", running);
  reply.Set("stdout", base::WriteJson(status).value_or("{}"));
  reply.Set("stderr", "");
  reply.Set("exit_code", starter && !running ? 1 : 0);
  return RouteReply{.body = base::WriteJson(reply).value_or("{}")};
}

bool WaitForAxRetry(int wake_fd,
                    base::TimeTicks deadline,
                    base::TimeDelta interval) {
  const auto remaining = deadline - base::TimeTicks::Now();
  if (!remaining.is_positive()) {
    return false;
  }
  pollfd wake = {wake_fd, POLLIN, 0};
  const auto delay = std::min(remaining, interval);
  return HANDLE_EINTR(poll(
             &wake, 1, static_cast<int>(delay.InMillisecondsRoundedUp()))) == 0;
}

base::expected<HostCommandResult, std::string> RunAxCommand(
    const base::CommandLine& command,
    base::TimeDelta timeout,
    int wake_fd,
    base::TimeTicks deadline) {
  const auto remaining = deadline - base::TimeTicks::Now();
  if (!remaining.is_positive()) {
    return base::unexpected("CuaDriver request timed out");
  }
  return RunHostCommand(command, std::min(timeout, remaining), wake_fd);
}

bool DriverRunning(const base::FilePath& binary,
                   base::TimeDelta timeout,
                   int wake_fd,
                   base::TimeTicks deadline) {
  base::CommandLine command(binary);
  command.AppendArg("status");
  const auto result = RunHostCommand(command, timeout, wake_fd);
  return result && result->exit_code == 0;
}

bool EnsureDriverRunning(const base::FilePath& binary,
                         int wake_fd,
                         base::TimeTicks deadline) {
  if (DriverRunning(binary, base::Seconds(5), wake_fd, deadline)) {
    return true;
  }
  // Use Launch Services so the installed app keeps its own TCC identity.
  // A custom configured binary can also connect to an already-running daemon.
  const base::FilePath app(kDriverApp);
  if (!base::DirectoryExists(app)) {
    return false;
  }
  base::CommandLine launch(base::FilePath("/usr/bin/open"));
  launch.AppendArg("-n");
  launch.AppendArg("-g");
  launch.AppendArg("-a");
  launch.AppendArgPath(app);
  launch.AppendArg("--args");
  launch.AppendArg("serve");
  const auto started =
      RunAxCommand(launch, base::Seconds(10), wake_fd, deadline);
  if (!started || started->exit_code != 0) {
    return false;
  }
  const auto ready_deadline =
      std::min(deadline, base::TimeTicks::Now() + base::Seconds(10));
  do {
    if (DriverRunning(binary, base::Seconds(2), wake_fd, ready_deadline)) {
      return true;
    }
  } while (WaitForAxRetry(wake_fd, ready_deadline, base::Milliseconds(250)));
  return false;
}

RouteReply RunLegacyAxWithLock(std::string_view action,
                               std::string_view args,
                               bool lifecycle,
                               int wake_fd) {
  const auto startup_deadline = base::TimeTicks::Now() + kAxStartupBudget;
  const auto binary = ResolveHostCuaDriver();
  if (!binary) {
    return Error("CuaDriver binary unavailable on the desktop host");
  }
  if (action == "status") {
    return DaemonStatus(
        DriverRunning(*binary, base::Seconds(5), wake_fd, startup_deadline),
        false);
  }
  if (action == "serve") {
    return DaemonStatus(EnsureDriverRunning(*binary, wake_fd, startup_deadline),
                        true);
  }

  base::CommandLine command(*binary);
  base::TimeDelta timeout = base::Seconds(60);
  if (action == "doctor") {
    command.AppendArg("doctor");
    command.AppendArg("--json");
    timeout = base::Seconds(30);
  } else if (action == "stop") {
    command.AppendArg("stop");
    timeout = base::Seconds(10);
  } else {
    if (!EnsureDriverRunning(*binary, wake_fd, startup_deadline)) {
      return Error("CuaDriver is not active in an accessible desktop session");
    }
    command.AppendArg("call");
    command.AppendArg(std::string(action));
    command.AppendArg(std::string(args));
  }
  auto result = RunHostCommand(command, timeout, wake_fd);
  if (!result) {
    return Error(result.error());
  }
  if (!lifecycle && result->exit_code != 0) {
    for (std::string_view marker :
         {"No cached AX state", "snapshot_id_required",
          "stale_element_token"}) {
      if (result->stdout_text.find(marker) != std::string::npos ||
          result->stderr_text.find(marker) != std::string::npos) {
        if (!result->stderr_text.empty() &&
            !result->stderr_text.ends_with('\n')) {
          result->stderr_text.push_back('\n');
        }
        result->stderr_text.append(
            "element address is stale: re-run get_window_state and resend "
            "with its new snapshot_id/element_token\n");
        break;
      }
    }
  }
  return AxReply(std::move(*result));
}

RouteReply RunLegacyAx(std::string_view action,
                       std::string_view body,
                       int wake_fd) {
  if (!IsLegacyAxActionName(action)) {
    return Error("Invalid AX action name");
  }
  const bool lifecycle = action == "serve" || action == "status" ||
                         action == "doctor" || action == "stop";
  const auto trimmed = base::TrimWhitespaceASCII(body, base::TRIM_ALL);
  const auto args = trimmed.empty() ? std::string_view("{}") : trimmed;
  if (!lifecycle && !base::JSONReader::ReadDict(args, base::JSON_PARSE_RFC)) {
    return Error("AX arguments must be a JSON object");
  }
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const auto deadline = base::TimeTicks::Now() + kAxLeaseWait;
  const auto home = base::GetHomeDir();
  if (!home.IsAbsolute()) {
    return Error("CuaDriver desktop I/O lock unavailable");
  }
  const auto app_data =
      apps_owner::StateDirectory::OpenAppData(home.AppendASCII(
          "Library/Application Support/ai.magicbeans.magican.desktop"));
  if (!app_data) {
    return Error("CuaDriver desktop I/O lock unavailable");
  }
  const auto coordination =
      app_data->OpenPrivateChild(apps_owner::kOwnerDirectory, /*create=*/true);
  if (!coordination) {
    return Error("CuaDriver desktop I/O lock unavailable");
  }
  const auto lease = coordination->AcquireCuaIoLease(deadline, wake_fd);
  if (!lease) {
    return Error("CuaDriver wait cancelled, unavailable, or timed out");
  }
  return RunLegacyAxWithLock(action, args, lifecycle, wake_fd);
}

}  // namespace

bool IsLegacyAxActionName(std::string_view action) {
  return !action.empty() && action.size() <= 128 &&
         base::IsAsciiAlpha(action.front()) &&
         std::ranges::all_of(action, [](char ch) {
           return base::IsAsciiAlphaNumeric(ch) || ch == '_' || ch == '-';
         });
}

std::optional<base::FilePath> ResolveHostCuaDriver() {
  auto env = base::Environment::Create();
  if (const auto configured = env->GetVar("MAGICIAN_CUA_DRIVER_BIN")) {
    if (auto path = ExecutablePath(base::FilePath(*configured))) {
      return path;
    }
  }
  if (const auto search = env->GetVar("PATH")) {
    for (const auto entry : base::SplitStringPiece(
             *search, ":", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL)) {
      if (auto path =
              ExecutablePath(base::FilePath(entry).AppendASCII(kDriverName))) {
        return path;
      }
    }
  }
  const auto home = base::GetHomeDir();
  if (home.IsAbsolute()) {
    if (auto path = ExecutablePath(home.AppendASCII(".local/bin/cua-driver"))) {
      return path;
    }
  }
  return ExecutablePath(base::FilePath(kBundledDriver));
}

std::optional<RouteReply> ReplyForHostGroup4(std::string_view method,
                                             std::string_view path,
                                             std::string_view body,
                                             int wake_fd) {
  if (method != "POST" || !path.starts_with(kAxPrefix)) {
    return std::nullopt;
  }
  return RunLegacyAx(path.substr(kAxPrefix.size()), body, wake_fd);
}

}  // namespace magican::host
