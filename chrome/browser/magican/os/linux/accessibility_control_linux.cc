// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/accessibility_control_linux.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/environment.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/no_destructor.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/os/linux/a11y_bus_linux.h"
#include "chrome/browser/magican/os/linux/permission_rules_linux.h"
#include "chrome/browser/magican/os/linux/session_linux.h"

namespace magican::os {

namespace {

constexpr char kShell[] = "/bin/sh";
// util-linux. Merged-/usr distributions have both; older ones only /bin.
constexpr const char* kSetsidPaths[] = {"/usr/bin/setsid", "/bin/setsid"};

std::optional<base::FilePath> ExecutableFile(base::FilePath path) {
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

std::optional<base::FilePath> Setsid() {
  for (const char* candidate : kSetsidPaths) {
    if (auto path = ExecutableFile(base::FilePath(candidate))) {
      return path;
    }
  }
  return std::nullopt;
}

class LinuxAccessibilityControlImpl final : public AccessibilityControl {
 public:
  OsAvailability Availability() const override {
    // Flatpak and Snap are out of P7's scope (design §4).
    return InAppSandbox() ? OsAvailability::kUnsupported
                          : OsAvailability::kSupported;
  }

  OsResult<PermissionGrant> ReadTrust() const override {
    if (InAppSandbox()) {
      return AccessibilityControl::ReadTrust();
    }
    return ReadA11yTrust();
  }

  OsResult<Command> SharedDriverCommand() const override {
    if (InAppSandbox()) {
      return AccessibilityControl::SharedDriverCommand();
    }
    const std::optional<base::FilePath> driver = ResolveLinuxCuaDriver();
    const std::optional<base::FilePath> setsid = Setsid();
    if (!driver || !setsid || !base::PathExists(base::FilePath(kShell))) {
      return base::unexpected(OsFailure{OsError::kUnavailable, {}});
    }
    // setsid -f forks into a new session and returns at once, like
    // `open -n -g -a` on macOS. The daemon keeps the browser's session
    // environment (DISPLAY, WAYLAND_DISPLAY, DBUS_SESSION_BUS_ADDRESS,
    // AT_SPI_BUS_ADDRESS and the rest).
    base::CommandLine command{base::FilePath(kShell)};
    command.AppendArg("-c");
    command.AppendArg("exec " + setsid->value() +
                      " -f \"$0\" serve </dev/null >/dev/null 2>&1");
    command.AppendArgPath(*driver);
    return Command{std::move(command), base::Seconds(10)};
  }

  OsResult<Command> EmbeddedDriverCommand(
      const base::FilePath& executable,
      const base::FilePath& socket,
      const base::FilePath& pid_file) const override {
    // The macOS argv without --host-bundle-id: Linux has no bundle identity.
    base::CommandLine command(executable);
    for (const char* argument :
         {"serve", "--embedded", "--no-overlay", "--socket"}) {
      command.AppendArg(argument);
    }
    command.AppendArgPath(socket);
    command.AppendArg("--pid-file");
    command.AppendArgPath(pid_file);
    command.AppendArg("--permission-mode");
    command.AppendArg("standard");
    return Command{std::move(command), base::Seconds(8)};
  }

  OsResult<Command> DriverProbeCommand(const base::FilePath& executable,
                                       DriverProbe probe,
                                       base::TimeDelta timeout) const override {
    base::CommandLine command(executable);
    command.AppendArg(probe == DriverProbe::kStatus ? "status" : "list-tools");
    return Command{std::move(command), timeout};
  }
};

}  // namespace

const AccessibilityControl& LinuxAccessibilityControl() {
  static const base::NoDestructor<LinuxAccessibilityControlImpl> control;
  return *control;
}

std::optional<base::FilePath> ResolveLinuxCuaDriver() {
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  for (base::FilePath& candidate :
       CuaDriverCandidates(env->GetVar("MAGICIAN_CUA_DRIVER_BIN"),
                           env->GetVar("PATH"), base::GetHomeDir())) {
    if (auto path = ExecutableFile(std::move(candidate))) {
      return path;
    }
  }
  return std::nullopt;
}

}  // namespace magican::os
