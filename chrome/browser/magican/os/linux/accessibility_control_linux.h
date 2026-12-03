// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_ACCESSIBILITY_CONTROL_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_ACCESSIBILITY_CONTROL_LINUX_H_

#include <optional>

#include "base/files/file_path.h"
#include "chrome/browser/magican/os/accessibility_control.h"

// CuaDriver over AT-SPI on the Linux desktop (P7-linux L6,
// plans/work/out/design-C1impl-p7-linux.md §1). Built only with use_dbus.
namespace magican::os {

// The browser's Linux adapter. ReadTrust blocks on the session bus: call it
// on a MayBlock worker, never on the UI or IO thread. The command methods
// only describe argv; the caller's runner spawns and reaps.
//
// SharedDriverCommand detaches `cua-driver serve` into its own session with
// `setsid -f`, through /bin/sh only to point the daemon's stdio at
// /dev/null: the runner's output pipes must close when setsid returns, and
// the daemon must escape the runner's process-group kill. The driver path
// is passed as "$0", never spliced into the script.
const AccessibilityControl& LinuxAccessibilityControl();

// The first executable regular file among CuaDriverCandidates, made
// absolute against the working directory. Reads the environment and the
// file system.
std::optional<base::FilePath> ResolveLinuxCuaDriver();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_ACCESSIBILITY_CONTROL_LINUX_H_
