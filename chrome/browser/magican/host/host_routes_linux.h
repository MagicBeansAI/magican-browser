// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_HOST_ROUTES_LINUX_H_
#define CHROME_BROWSER_MAGICAN_HOST_HOST_ROUTES_LINUX_H_

#include <string>
#include <string_view>

#include "chrome/browser/magican/host/host_routes.h"
#include "chrome/browser/magican/host/native_route_reply.h"
#include "chrome/browser/magican/os/permission_status.h"

// The :3017 gateway on the Linux desktop (P7-linux L9,
// plans/work/out/design-C1impl-p7-linux.md §1). There is no Tauri desktop
// to forward to: the browser answers every admitted request, and a route
// without a Linux handler answers 501 {"ok":false,"error":"not available on
// Linux"}. Magician's engine already degrades on that 501.
namespace magican::host {

// 501 Not Implemented with the fixed body above.
RouteReply LinuxUnsupportedReply();

// GET /host/automation/status: the desktop's automation_status contract
// (Magician desktop/src-tauri/src/host_gateway.rs) as Linux fills it:
// platform "linux", no AppleScript, no native automation, Accessibility
// "not applicable", and CuaDriver over AT-SPI. Pure.
std::string LinuxAutomationStatusBody(bool cua_driver,
                                      bool desktop_session,
                                      bool screen_capture,
                                      std::string_view version);

// GET /host/permissions/status rows from the Linux adapters. Rows Linux
// does not have (speech recognition, Full Disk Access, Messages automation)
// are "unknown". cua_driver is "missing" without a driver or a desktop
// session and "unknown" otherwise: verifying it would start the daemon,
// which a quiet read must not do. Pure.
PermissionWords LinuxPermissionWordsFor(
    const os::OsResult<os::PermissionGrant>& microphone,
    const os::OsResult<os::PermissionGrant>& input_monitoring,
    const os::OsResult<os::PermissionGrant>& accessibility,
    const os::OsResult<os::PermissionGrant>& screen_recording,
    bool cua_driver,
    bool desktop_session);

// The same rows, read now. Blocks on the session bus, the X server and the
// file system: call on the gateway worker.
PermissionWords ReadLinuxPermissionWords();

// $DISPLAY or $WAYLAND_DISPLAY is set and non-empty, as Magician's
// runtime_core::cua::has_desktop_session decides.
bool HasLinuxDesktopSession();

// Every admitted request that ReplyForAppOpen and ReplyForRoute did not
// answer. Never forwards; never nullopt. POST /host/screen/capture captures
// in process (os/linux/capture_linux.h) and POST /host/ax/* drives the
// shared CuaDriver daemon (host_group4.h); both block this worker.
RouteReply ReplyForLinuxHost(std::string_view method,
                             std::string_view path,
                             std::string_view body,
                             int wake_fd);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_HOST_ROUTES_LINUX_H_
