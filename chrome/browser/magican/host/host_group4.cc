// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_group4.h"

#include <poll.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/threading/platform_thread.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "base/uuid.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/host/host_route_process.h"
#include "chrome/browser/magican/os/accessibility_control.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/apps_owner/cua_daemon_channel.h"
#include "chrome/browser/magican/apps_owner/desktop_cua_fence.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"
#include "chrome/browser/magican/os/browser_accessibility_control_mac.h"
#endif

#if BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/os/linux/accessibility_control_linux.h"
#endif

namespace magican::host {
namespace {

constexpr std::string_view kAxPrefix = "/host/ax/";
#if BUILDFLAG(IS_MAC)
constexpr char kDriverName[] = "cua-driver";
constexpr char kBundledDriver[] =
    "/Applications/CuaDriver.app/Contents/MacOS/cua-driver";
#endif
// Keep queue wait + startup + CLI below the gateway's 130-second response
// deadline. Start each execution budget after its preceding phase.
constexpr auto kAxLeaseWait = base::Seconds(40);
constexpr auto kAxStartupBudget = base::Seconds(25);

const os::AccessibilityControl& PlatformAccessibilityControl() {
#if BUILDFLAG(IS_MAC)
  return os::BrowserAccessibilityControl();
#else
  return os::LinuxAccessibilityControl();
#endif
}

#if BUILDFLAG(IS_MAC)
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
#endif  // BUILDFLAG(IS_MAC)

#if BUILDFLAG(IS_LINUX)
// Linux has no typed Apps owner or private daemon (they stay macOS-only in
// P7), so legacy AX calls only take turns among themselves, in this
// process. Held for the whole call, like the macOS cua-io lease.
std::atomic<bool> g_linux_ax_busy{false};

class LinuxAxLease {
 public:
  LinuxAxLease() = default;
  LinuxAxLease(LinuxAxLease&& other)
      : held_(std::exchange(other.held_, false)) {}
  LinuxAxLease& operator=(LinuxAxLease&&) = delete;
  ~LinuxAxLease() {
    if (held_) {
      g_linux_ax_busy.store(false);
    }
  }

  // nullopt when `wake_fd` closes or `deadline` passes first.
  static std::optional<LinuxAxLease> Acquire(base::TimeTicks deadline,
                                             int wake_fd) {
    pollfd wake = {wake_fd, POLLIN, 0};
    for (;;) {
      if (wake_fd >= 0 && HANDLE_EINTR(poll(&wake, 1, 0)) != 0) {
        return std::nullopt;
      }
      if (!g_linux_ax_busy.exchange(true)) {
        LinuxAxLease lease;
        lease.held_ = true;
        return lease;
      }
      const auto remaining = deadline - base::TimeTicks::Now();
      if (!remaining.is_positive()) {
        return std::nullopt;
      }
      const auto delay = std::min(remaining, base::Milliseconds(50));
      if (wake_fd >= 0 &&
          HANDLE_EINTR(poll(
              &wake, 1, static_cast<int>(delay.InMillisecondsRoundedUp()))) !=
              0) {
        return std::nullopt;
      }
      if (wake_fd < 0) {
        base::PlatformThread::Sleep(delay);
      }
    }
  }

 private:
  bool held_ = false;
};
#endif  // BUILDFLAG(IS_LINUX)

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
  const auto probe = PlatformAccessibilityControl().DriverProbeCommand(
      binary, os::DriverProbe::kStatus, timeout);
  if (!probe) {
    return false;
  }
  const auto result = RunAxCommand(probe->argv, probe->timeout, wake_fd,
                                   deadline);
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
  // Linux detaches `cua-driver serve` into its own session instead.
  const auto launch = PlatformAccessibilityControl().SharedDriverCommand();
  if (!launch) {
    return false;
  }
  const auto started =
      RunAxCommand(launch->argv, launch->timeout, wake_fd, deadline);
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

RouteReply LegacyCallReply(HostCommandResult result) {
  if (result.exit_code != 0) {
    for (std::string_view marker :
         {"No cached AX state", "snapshot_id_required",
          "stale_element_token"}) {
      if (result.stdout_text.find(marker) != std::string::npos ||
          result.stderr_text.find(marker) != std::string::npos) {
        if (!result.stderr_text.empty() &&
            !result.stderr_text.ends_with('\n')) {
          result.stderr_text.push_back('\n');
        }
        result.stderr_text.append(
            "element address is stale: re-run get_window_state and resend "
            "with its new snapshot_id/element_token\n");
        break;
      }
    }
  }
  return AxReply(std::move(result));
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
  return lifecycle ? AxReply(std::move(*result))
                   : LegacyCallReply(std::move(*result));
}

#if BUILDFLAG(IS_MAC)
std::optional<base::FilePath> DefaultDriverSocket(
    const base::FilePath& binary,
    base::TimeTicks deadline,
    int wake_fd) {
  const auto command = PlatformAccessibilityControl().DriverProbeCommand(
      binary, os::DriverProbe::kStatus, base::Seconds(5));
  if (!command) {
    return std::nullopt;
  }
  const auto status =
      RunAxCommand(command->argv, command->timeout, wake_fd, deadline);
  if (!status || status->exit_code != 0) {
    return std::nullopt;
  }
  for (auto line : base::SplitStringPiece(status->stdout_text, "\n",
                                          base::TRIM_WHITESPACE,
                                          base::SPLIT_WANT_NONEMPTY)) {
    if (line.starts_with("socket: ")) {
      base::FilePath path(line.substr(sizeof("socket: ") - 1));
      if (path.IsAbsolute() && !path.ReferencesParent()) {
        return path;
      }
      return std::nullopt;
    }
  }
  return std::nullopt;
}

std::optional<HostCommandResult> DecodeLegacyCall(
    const base::DictValue& response) {
  const auto ok = response.FindBool("ok");
  if (!ok) {
    return std::nullopt;
  }
  HostCommandResult result;
  result.exit_code = 0;
  if (!*ok) {
    const auto* error = response.FindString("error");
    if (!error) {
      return std::nullopt;
    }
    result.exit_code = response.FindInt("exit_code").value_or(1);
    result.stderr_text = base::StrCat({*error, "\n"});
    return result;
  }
  const auto* output = response.FindDict("result");
  if (!output) {
    return std::nullopt;
  }
  const base::ListValue* content = output->FindList("content");
  if (const auto* structured = output->Find("structuredContent")) {
    auto value = structured->Clone();
    if (content && value.is_dict()) {
      for (const auto& entry : *content) {
        const auto* dict = entry.GetIfDict();
        const auto* type = dict ? dict->FindString("type") : nullptr;
        if (!type || *type != "image") {
          continue;
        }
        const auto* data = dict->FindString("data");
        const auto* mime = dict->FindString("mimeType");
        if (data) {
          value.GetDict().Set("screenshot_png_b64", *data);
          value.GetDict().Set("screenshot_mime_type",
                              mime ? *mime : "image/png");
        }
      }
    }
    const auto json = base::WriteJson(value);
    if (!json) {
      return std::nullopt;
    }
    result.stdout_text = base::StrCat({*json, "\n"});
  } else if (content) {
    for (const auto& entry : *content) {
      const auto* dict = entry.GetIfDict();
      const auto* type = dict ? dict->FindString("type") : nullptr;
      const auto* text = dict ? dict->FindString("text") : nullptr;
      if (type && *type == "text" && text) {
        result.stdout_text.append(*text);
        result.stdout_text.push_back('\n');
      }
    }
  }
  return result;
}

RouteReply RunFencedLegacyAx(const apps_owner::StateDirectory& coordination,
                            std::string_view action,
                            std::string_view args,
                            bool lifecycle,
                            int wake_fd) {
  using apps_owner::ClearCuaFence;
  using apps_owner::CuaDaemonExited;
  using apps_owner::StopFencedCuaDaemon;

  if (action == "status" || action == "doctor") {
    return RunLegacyAxWithLock(action, args, lifecycle, wake_fd);
  }
  const auto stop_deadline = [] {
    return base::TimeTicks::Now() + base::Seconds(5);
  };
  const auto pending = apps_owner::ReadCuaFence(coordination);
  if (!pending) {
    return Error("CuaDriver completion state unavailable");
  }
  if (*pending) {
    if (action == "stop") {
      if (StopFencedCuaDaemon(**pending, stop_deadline(), wake_fd) &&
          ClearCuaFence(coordination)) {
        return AxReply(HostCommandResult{.exit_code = 0});
      }
      return Error("CuaDriver is still settling; retry stop");
    }
    if (!CuaDaemonExited(**pending) || !ClearCuaFence(coordination)) {
      return Error("Prior CuaDriver work is unresolved; stop CuaDriver first");
    }
  }
  if (action == "serve") {
    return RunLegacyAxWithLock(action, args, lifecycle, wake_fd);
  }

  const auto startup_deadline = base::TimeTicks::Now() + kAxStartupBudget;
  const auto binary = ResolveHostCuaDriver();
  if (!binary || (action != "stop" &&
                  !EnsureDriverRunning(*binary, wake_fd, startup_deadline))) {
    return Error("CuaDriver is not active in an accessible desktop session");
  }
  const auto path = DefaultDriverSocket(*binary, startup_deadline, wake_fd);
  if (!path) {
    return Error("CuaDriver socket unavailable");
  }
  const auto socket =
      apps_owner::ConnectCuaDaemon(*path, startup_deadline, wake_fd);
  const auto generation =
      socket.is_valid() ? apps_owner::IdentifyCuaDaemon(socket.get(), *path)
                        : std::nullopt;
  if (!generation) {
    return Error("Could not identify the CuaDriver generation");
  }
  if (action == "stop") {
    if (!apps_owner::RecordCuaFence(coordination, *generation)) {
      return Error("Could not fence the CuaDriver generation");
    }
    if (StopFencedCuaDaemon(*generation, stop_deadline(), wake_fd) &&
        ClearCuaFence(coordination)) {
      return AxReply(HostCommandResult{.exit_code = 0});
    }
    return Error("CuaDriver is still settling; retry stop");
  }

  auto arguments = base::JSONReader::ReadDict(args, base::JSON_PARSE_RFC);
  if (!arguments) {
    return Error("AX arguments must be a JSON object");
  }
  // The CLI also strips top-level transport-reserved arguments.
  std::vector<std::string> reserved;
  for (const auto [name, value] : *arguments) {
    if (name.starts_with('_')) {
      reserved.emplace_back(name);
    }
  }
  for (const auto& name : reserved) {
    arguments->Remove(name);
  }
  const auto* session = arguments->FindString("session");
  const bool named = session && !session->empty() && *session != "default";
  const std::string transport =
      named ? "cli-explicit"
            : base::StrCat(
                  {"cli-", base::Uuid::GenerateRandomV4().AsLowercaseString()});
  base::DictValue request;
  request.Set("method", "call");
  request.Set("name", action);
  request.Set("args", std::move(*arguments));
  request.Set("session_id", transport);
  request.Set("observation_origin", "direct");
  constexpr size_t kWireLimit = 4 * 1024 * 1024;
  const auto response = apps_owner::ExchangeCompatibleCuaCall(
      socket.get(), generation->pid, startup_deadline,
      [&] { return apps_owner::RecordCuaFence(coordination, *generation); },
      request, kWireLimit, base::Seconds(60), wake_fd);
  if (!response) {
    using apps_owner::CuaCallFailure;
    switch (response.error()) {
      case CuaCallFailure::kIncompatibleDaemon:
        return Error("CuaDriver daemon compatibility could not be verified");
      case CuaCallFailure::kFenceUnavailable:
        return Error("Could not fence the CuaDriver generation");
      case CuaCallFailure::kUnconfirmedResponse:
        break;  // Settle the recorded generation before releasing the lease.
    }
  }
  auto result = response ? DecodeLegacyCall(*response) : std::nullopt;
  bool terminal = result.has_value();
  if (terminal && !named) {
    base::DictValue cleanup;
    cleanup.Set("method", "session_end");
    cleanup.Set("session_id", transport);
    const auto cleaned = apps_owner::ExchangeCuaRequest(
        socket.get(), cleanup, 4096,
        base::TimeTicks::Now() + base::Seconds(2), wake_fd);
    terminal = cleaned && cleaned->FindBool("ok").value_or(false);
  }
  if (terminal || StopFencedCuaDaemon(*generation, stop_deadline(), wake_fd)) {
    ClearCuaFence(coordination);
  }
  if (!result) {
    return Error("CuaDriver completion could not be confirmed; do not replay "
                 "the action automatically");
  }
  constexpr size_t kLegacyOutputLimit = 2 * 1024 * 1024;
  if (result->stdout_text.size() > kLegacyOutputLimit ||
      result->stderr_text.size() > kLegacyOutputLimit) {
    return Error("CuaDriver completed; its reply exceeded the output limit");
  }
  return LegacyCallReply(std::move(*result));
}
#endif  // BUILDFLAG(IS_MAC)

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
#if BUILDFLAG(IS_LINUX)
  const auto lease = LinuxAxLease::Acquire(deadline, wake_fd);
  if (!lease) {
    return Error("CuaDriver wait cancelled, unavailable, or timed out");
  }
  return RunLegacyAxWithLock(action, args, lifecycle, wake_fd);
#else
  const auto coordination = apps_owner::OpenDesktopCuaCoordination();
  if (!coordination) {
    return Error("CuaDriver coordination unavailable");
  }
  const auto lease = coordination->AcquireCuaIoLease(deadline, wake_fd);
  if (!lease) {
    return Error("CuaDriver wait cancelled, unavailable, or timed out");
  }
  return RunFencedLegacyAx(*coordination, action, args, lifecycle, wake_fd);
#endif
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
#if BUILDFLAG(IS_LINUX)
  // The same candidates, without the macOS app bundle.
  return os::ResolveLinuxCuaDriver();
#else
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
#endif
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
