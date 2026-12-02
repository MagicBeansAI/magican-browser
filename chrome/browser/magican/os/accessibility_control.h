// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_ACCESSIBILITY_CONTROL_H_
#define CHROME_BROWSER_MAGICAN_OS_ACCESSIBILITY_CONTROL_H_

#include "base/files/file_path.h"
#include "chrome/browser/magican/os/command.h"
#include "chrome/browser/magican/os/permission_status.h"

namespace magican::os {

enum class DriverProbe { kStatus, kListTools };

class AccessibilityControl {
 public:
  virtual ~AccessibilityControl() = default;
  virtual OsAvailability Availability() const;
  virtual OsResult<PermissionGrant> ReadTrust() const;
  // The installed CuaDriver.app and the retained embedded child have
  // distinct process identities. These methods only describe their argv.
  virtual OsResult<Command> SharedDriverCommand() const;
  virtual OsResult<Command> EmbeddedDriverCommand(
      const base::FilePath& executable,
      const base::FilePath& socket,
      const base::FilePath& pid_file) const;
  virtual OsResult<Command> DriverProbeCommand(const base::FilePath& executable,
                                               DriverProbe probe,
                                               base::TimeDelta timeout) const;
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_ACCESSIBILITY_CONTROL_H_
