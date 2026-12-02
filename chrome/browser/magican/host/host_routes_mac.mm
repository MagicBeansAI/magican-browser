// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_routes.h"

#import <ApplicationServices/ApplicationServices.h>
#import <CoreServices/CoreServices.h>
#import <IOKit/hidsystem/IOHIDLib.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/base_paths.h"
#include "base/containers/span.h"
#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/json/json_reader.h"
#include "base/path_service.h"
#include "base/posix/eintr_wrapper.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/strings/string_util.h"
#include "base/strings/string_view_util.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_mac.h"

namespace magican::host {
namespace {

constexpr size_t kOutputCap = 64 * 1024;
constexpr auto kProbeBudget = base::Seconds(15);

// The gateway task is MayBlock and does not allow base sync primitives.
// WaitForExitWithTimeout asserts those primitives, so the helper is reaped
// here. kLost means another waiter already collected the child.
enum class Reap { kExited, kTimeout, kLost };

Reap ReapChild(base::Process* process, base::TimeDelta budget, int* exit_code) {
  const auto deadline =
      base::TimeTicks::Now() + std::max(budget, base::TimeDelta());
  while (process->IsValid()) {
    int status = 0;
    const pid_t pid =
        HANDLE_EINTR(waitpid(process->Handle(), &status, WNOHANG));
    if (pid == process->Handle()) {
      if (exit_code) {
        *exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
      }
      process->Close();
      return Reap::kExited;
    }
    if (pid < 0) {
      process->Close();
      return Reap::kLost;
    }
    const auto remaining = deadline - base::TimeTicks::Now();
    if (!remaining.is_positive()) {
      return Reap::kTimeout;
    }
    const int timeout = static_cast<int>(
        std::min<int64_t>(remaining.InMillisecondsRoundedUp(), 200));
    if (poll(nullptr, 0, timeout) < 0 && errno != EINTR) {
      return Reap::kTimeout;
    }
  }
  return Reap::kLost;
}

void StopChild(base::Process* process) {
  if (!process->IsValid()) {
    return;
  }
  process->Terminate(1, false);
  if (ReapChild(process, base::Seconds(2), nullptr) == Reap::kTimeout &&
      process->IsValid()) {
    kill(process->Handle(), SIGKILL);
    ReapChild(process, base::Seconds(1), nullptr);
  }
}

std::string Trimmed(std::string_view value) {
  return std::string(base::TrimWhitespaceASCII(value, base::TRIM_ALL));
}

bool IsExecutableFile(const base::FilePath& path) {
  if (path.empty() || !base::PathExists(path) ||
      base::DirectoryExists(path)) {
    return false;
  }
  int mode = 0;
  if (!base::GetPosixFilePermissions(path, &mode)) {
    return false;
  }
  // Match the desktop helper: any execute bit, and keep a symlink shim.
  return (mode & 0111) != 0;
}

std::optional<base::FilePath> AbsoluteExecutable(const base::FilePath& path) {
  base::FilePath full = path;
  if (!full.IsAbsolute()) {
    base::FilePath cwd;
    if (!base::GetCurrentDirectory(&cwd)) {
      return std::nullopt;
    }
    full = cwd.Append(path);
  }
  if (!IsExecutableFile(full)) {
    return std::nullopt;
  }
  return full;
}

std::optional<base::FilePath> SearchPath(base::Environment& env,
                                         std::string_view name) {
  const std::optional<std::string> path = env.GetVar("PATH");
  if (!path) {
    return std::nullopt;
  }
  for (size_t start = 0; start <= path->size();) {
    const size_t colon = path->find(':', start);
    const size_t end = colon == std::string::npos ? path->size() : colon;
    const std::string dir = path->substr(start, end - start);
    base::FilePath candidate;
    if (dir.empty()) {
      base::FilePath cwd;
      if (base::GetCurrentDirectory(&cwd)) {
        candidate = cwd.AppendASCII(std::string(name));
      }
    } else {
      candidate = base::FilePath(dir).AppendASCII(std::string(name));
    }
    if (auto found = AbsoluteExecutable(candidate)) {
      return found;
    }
    if (colon == std::string::npos) {
      break;
    }
    start = colon + 1;
  }
  return std::nullopt;
}

// A value with no slash is a PATH name. Anything else is a file path.
// An explicit value that does not resolve does not fall through.
std::optional<base::FilePath> ResolveExplicit(base::Environment& env,
                                              std::string_view raw) {
  const std::string value = Trimmed(raw);
  if (value.empty()) {
    return std::nullopt;
  }
  if (value.find('/') == std::string::npos) {
    return SearchPath(env, value);
  }
  return AbsoluteExecutable(base::FilePath(value));
}

std::optional<base::FilePath> ResolveSpeechHelper(
    const settings::RouteSettings& settings,
    base::Environment& env) {
  if (const auto configured = env.GetVar("MAGICIAN_MACOS_SPEECH_HELPER_BIN")) {
    if (!Trimmed(*configured).empty()) {
      return ResolveExplicit(env, *configured);
    }
  }
  if (!Trimmed(settings.speech_helper_bin).empty()) {
    return ResolveExplicit(env, settings.speech_helper_bin);
  }
  base::FilePath exe;
  if (base::PathService::Get(base::FILE_EXE, &exe)) {
    const base::FilePath sibling =
        exe.DirName().AppendASCII("magician-macos-speech-helper.bin");
    if (auto found = AbsoluteExecutable(sibling)) {
      return found;
    }
  }
  if (const auto target = env.GetVar("CARGO_TARGET_DIR")) {
    if (!Trimmed(*target).empty()) {
      const base::FilePath candidate =
          base::FilePath(Trimmed(*target))
              .AppendASCII("macos-presence-host")
              .AppendASCII("debug")
              .AppendASCII("magician-macos-speech-helper");
      if (auto found = AbsoluteExecutable(candidate)) {
        return found;
      }
    }
  }
  return SearchPath(env, "magician-macos-speech-helper");
}

std::optional<std::string> CaptureStdout(const base::FilePath& exe,
                                         std::string_view arg) {
  int raw[2] = {-1, -1};
  if (pipe(raw) != 0) {
    return std::nullopt;
  }
  base::ScopedFD read_end(raw[0]);
  base::ScopedFD write_end(raw[1]);
  base::SetCloseOnExec(read_end.get());
  base::SetCloseOnExec(write_end.get());
  base::ScopedFD devnull_in(HANDLE_EINTR(open("/dev/null", O_RDONLY)));
  base::ScopedFD devnull_out(HANDLE_EINTR(open("/dev/null", O_WRONLY)));
  if (!devnull_in.is_valid() || !devnull_out.is_valid()) {
    return std::nullopt;
  }
  base::SetCloseOnExec(devnull_in.get());
  base::SetCloseOnExec(devnull_out.get());

  base::LaunchOptions options;
  options.fds_to_remap.emplace_back(devnull_in.get(), STDIN_FILENO);
  options.fds_to_remap.emplace_back(write_end.get(), STDOUT_FILENO);
  options.fds_to_remap.emplace_back(devnull_out.get(), STDERR_FILENO);
  const std::vector<std::string> argv = {exe.value(), std::string(arg)};
  base::Process process = base::LaunchProcess(argv, options);
  write_end.reset();
  devnull_in.reset();
  devnull_out.reset();
  if (!process.IsValid() || !base::SetNonBlocking(read_end.get())) {
    StopChild(&process);
    return std::nullopt;
  }

  std::string output;
  const auto deadline = base::TimeTicks::Now() + kProbeBudget;
  std::array<char, 4096> buffer;
  bool overflow = false;
  while (output.size() < kOutputCap) {
    const auto remaining = deadline - base::TimeTicks::Now();
    if (!remaining.is_positive()) {
      break;
    }
    pollfd fd{read_end.get(), POLLIN, 0};
    const int timeout = static_cast<int>(
        std::min<int64_t>(remaining.InMillisecondsRoundedUp(), INT_MAX));
    const int ready = HANDLE_EINTR(poll(&fd, 1, timeout));
    if (ready < 0) {
      break;
    }
    if (ready == 0) {
      continue;
    }
    const auto pending = base::span(buffer);
    const ssize_t n =
        HANDLE_EINTR(read(read_end.get(), pending.data(), pending.size()));
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      continue;
    }
    if (n <= 0) {
      break;
    }
    const size_t count = static_cast<size_t>(n);
    if (output.size() + count > kOutputCap) {
      overflow = true;
      break;
    }
    output.append(base::as_string_view(pending.first(count)));
  }

  int exit_code = -1;
  base::TimeDelta wait = deadline - base::TimeTicks::Now();
  if (!wait.is_positive()) {
    wait = base::TimeDelta();
  }
  const Reap reaped = ReapChild(&process, wait, &exit_code);
  if (overflow || reaped != Reap::kExited || exit_code != 0) {
    StopChild(&process);
    return std::nullopt;
  }
  return output;
}

std::string SpeechWord(const settings::RouteSettings& settings) {
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  const std::optional<base::FilePath> helper =
      ResolveSpeechHelper(settings, *env);
  if (!helper) {
    return "unknown";
  }
  // `status` reads authorizationStatus. It does not request access.
  const std::optional<std::string> output = CaptureStdout(*helper, "status");
  if (!output) {
    return "unknown";
  }
  const std::optional<base::Value> parsed =
      base::JSONReader::Read(*output, base::JSON_PARSE_RFC);
  if (!parsed || !parsed->is_dict()) {
    return "unknown";
  }
  const std::string* status = parsed->GetDict().FindString("status");
  if (!status) {
    return "unknown";
  }
  if (*status == "authorized") {
    return "granted";
  }
  if (*status == "denied" || *status == "restricted") {
    return "missing";
  }
  return "unknown";
}

std::string InputMonitoringWord() {
  // Check only. IOHIDRequestAccess is the call that can prompt.
  switch (IOHIDCheckAccess(kIOHIDRequestTypeListenEvent)) {
    case kIOHIDAccessTypeGranted:
      return "granted";
    case kIOHIDAccessTypeDenied:
      return "missing";
    case kIOHIDAccessTypeUnknown:
    default:
      return "unknown";
  }
}

std::string AutomationWord() {
  // askUserIfNeeded is false, so this does not prompt. noErr is granted.
  // errAEEventNotPermitted (-1743) is missing. -1744 would have prompted,
  // and procNotFound means Messages is not running; both stay unknown.
  // Launching Messages is the prompting path, so this does not launch it.
  constexpr char kBundle[] = "com.apple.MobileSMS";
  AEAddressDesc target = {};
  const OSStatus created =
      AECreateDesc(typeApplicationBundleID, kBundle, sizeof(kBundle) - 1,
                   &target);
  if (created != noErr) {
    return "unknown";
  }
  const OSStatus status = AEDeterminePermissionToAutomateTarget(
      &target, typeWildCard, typeWildCard, false);
  AEDisposeDesc(&target);
  if (status == noErr) {
    return "granted";
  }
  if (status == errAEEventNotPermitted) {
    return "missing";
  }
  return "unknown";
}

std::string CuaWord() {
  // Presence only. Starting the driver daemon is not a status read.
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  std::vector<base::FilePath> candidates;
  if (const auto explicit_bin = env->GetVar("MAGICIAN_CUA_DRIVER_BIN")) {
    if (!explicit_bin->empty()) {
      candidates.emplace_back(*explicit_bin);
    }
  }
  if (const auto path = env->GetVar("PATH")) {
    for (size_t start = 0; start <= path->size();) {
      const size_t colon = path->find(':', start);
      const size_t end = colon == std::string::npos ? path->size() : colon;
      const std::string dir = path->substr(start, end - start);
      if (dir.empty()) {
        base::FilePath cwd;
        if (base::GetCurrentDirectory(&cwd)) {
          candidates.push_back(cwd.AppendASCII("cua-driver"));
        }
      } else {
        candidates.push_back(base::FilePath(dir).AppendASCII("cua-driver"));
      }
      if (colon == std::string::npos) {
        break;
      }
      start = colon + 1;
    }
  }
  if (const auto home = env->GetVar("HOME"); home && !home->empty()) {
    candidates.push_back(base::FilePath(*home)
                             .AppendASCII(".local")
                             .AppendASCII("bin")
                             .AppendASCII("cua-driver"));
  }
  for (const base::FilePath& candidate : candidates) {
    if (AbsoluteExecutable(candidate)) {
      return "unknown";
    }
  }
  return "missing";
}

}  // namespace

PermissionWords ReadPermissionWords(const settings::RouteSettings& settings) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  PermissionWords words;
  if (const std::unique_ptr<credential::TccStatusSource> tcc =
          credential::CreateMacTccStatus()) {
    const credential::TccStatuses statuses = tcc->Read();
    words.microphone = statuses.microphone;
    words.accessibility = statuses.accessibility;
    words.screen_recording = statuses.screen_recording;
    words.full_disk_access = statuses.full_disk_access;
  }
  words.input_monitoring = InputMonitoringWord();
  words.speech_recognition = SpeechWord(settings);
  words.automation_messages = AutomationWord();
  words.cua_driver = CuaWord();
  return words;
}

}  // namespace magican::host
