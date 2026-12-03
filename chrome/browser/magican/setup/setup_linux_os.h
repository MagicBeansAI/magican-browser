// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETUP_SETUP_LINUX_OS_H_
#define CHROME_BROWSER_MAGICAN_SETUP_SETUP_LINUX_OS_H_

#include "chrome/browser/magican/os/permission_request.h"
#include "chrome/browser/magican/os/permission_status.h"

namespace magican::setup {

// The Linux OS adapters the checklist reads and asks through (P7-linux L14).
// P7-linux L6 and L8 provide them (PermissionStatus, and PermissionRequest
// for accessibility and screen recording), and the browser registers them
// once at startup. Both must live for the whole process. With none
// registered, every permission row reads "unknown" and no row's action does
// anything: the checklist never invents a grant.
struct LinuxSetupOs {
  const os::PermissionStatus* status = nullptr;
  os::PermissionRequest* request = nullptr;
};

// UI thread, at startup. Passing {} clears them.
void SetLinuxSetupOs(LinuxSetupOs adapters);

// Called once from ChromeBrowserMainParts::PostBrowserStart (Linux). It is
// the merge point for the Linux adapters, which live on the P7-linux L6/L8
// branch (wt/p7-linux-ax), so on this branch it registers nothing and every
// permission row reads "unknown". See the body in setup_ui_linux.cc for the
// exact lines the ax merge adds.
void RegisterLinuxSetupOs();

}  // namespace magican::setup

#endif  // CHROME_BROWSER_MAGICAN_SETUP_SETUP_LINUX_OS_H_
