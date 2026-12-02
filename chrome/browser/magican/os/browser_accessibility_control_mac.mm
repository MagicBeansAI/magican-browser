// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/browser_accessibility_control_mac.h"

#import <ApplicationServices/ApplicationServices.h>

#include <utility>

#include "base/files/file_util.h"
#include "base/no_destructor.h"

namespace magican::os {
namespace {

class MacAccessibilityControl final : public AccessibilityControl {
 public:
  OsAvailability Availability() const override {
    return OsAvailability::kSupported;
  }

  OsResult<PermissionGrant> ReadTrust() const override {
    return AXIsProcessTrusted() ? PermissionGrant::kGranted
                                : PermissionGrant::kMissing;
  }

  OsResult<Command> SharedDriverCommand() const override {
    const base::FilePath app("/Applications/CuaDriver.app");
    if (!base::DirectoryExists(app)) {
      return base::unexpected(OsFailure{OsError::kUnavailable, {}});
    }
    base::CommandLine command(base::FilePath("/usr/bin/open"));
    command.AppendArg("-n");
    command.AppendArg("-g");
    command.AppendArg("-a");
    command.AppendArgPath(app);
    command.AppendArg("--args");
    command.AppendArg("serve");
    return Command{std::move(command), base::Seconds(10)};
  }

  OsResult<Command> EmbeddedDriverCommand(
      const base::FilePath& executable,
      const base::FilePath& socket,
      const base::FilePath& pid_file) const override {
    base::CommandLine command(executable);
    for (const char* argument :
         {"serve", "--embedded", "--no-overlay", "--socket"}) {
      command.AppendArg(argument);
    }
    command.AppendArgPath(socket);
    command.AppendArg("--pid-file");
    command.AppendArgPath(pid_file);
    command.AppendArg("--host-bundle-id");
    command.AppendArg("ai.magicbeans.magican");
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

const AccessibilityControl& BrowserAccessibilityControl() {
  static const base::NoDestructor<MacAccessibilityControl> control;
  return *control;
}

}  // namespace magican::os
