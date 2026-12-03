// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_SCREENSHOT_PORTAL_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_SCREENSHOT_PORTAL_LINUX_H_

#include <optional>
#include <string>
#include <string_view>

#include "chrome/browser/magican/os/capture.h"
#include "chrome/browser/magican/os/linux/capture_rules_linux.h"

// The Wayland fallback when no ScreenCast restore token is held (P7-linux
// L8, plans/work/out/design-C1impl-p7-linux.md §1): one
// org.freedesktop.portal.Screenshot call with interactive=false. The portal
// may ask the user once whether this app may take screenshots; it never
// shows a picker. The file it writes is read, then deleted.
namespace magican::os {

// The Request object path the portal will use for `handle_token`, derived
// from this connection's unique name (":1.42" gives
// /org/freedesktop/portal/desktop/request/1_42/<token>). Empty when the name
// is not a unique name. Pure.
std::string PortalRequestPath(std::string_view unique_name,
                              std::string_view handle_token);

// The whole desktop, cropped to `region` when one is given. Blocks on the
// session bus and the file system for up to about 40 seconds: call on a
// worker with base::MayBlock() and base::WithBaseSyncPrimitives().
OsResult<ScreenCapture> TakePortalScreenshot(
    const std::optional<PixelRect>& region);

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_SCREENSHOT_PORTAL_LINUX_H_
