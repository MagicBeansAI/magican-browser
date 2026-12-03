// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_HOST_ROUTES_H_
#define CHROME_BROWSER_MAGICAN_HOST_HOST_ROUTES_H_

#include <optional>
#include <string>
#include <string_view>

#include "chrome/browser/magican/host/app_open_bridge.h"
#include "chrome/browser/magican/host/native_route_reply.h"
#include "chrome/browser/magican/settings/settings_document.h"

namespace magican::host {

// The eight rows GET /host/permissions/status returns, in desktop order.
// Words are granted, missing, or unknown. Anything else is written unknown.
struct PermissionWords {
  std::string microphone = "unknown";
  std::string input_monitoring = "unknown";
  std::string accessibility = "unknown";
  std::string speech_recognition = "unknown";
  std::string full_disk_access = "unknown";
  std::string automation_messages = "unknown";
  std::string screen_recording = "unknown";
  std::string cua_driver = "unknown";
};

// Route check-in adds a browser duty to the corresponding permission. The
// aggregate still accounts for Desktop until its remaining duties have moved.
struct BrowserPermissionRows {
  bool screen_recording = false;
  bool full_disk_access = false;
  bool speech_recognition = false;

  bool any() const {
    return screen_recording || full_disk_access || speech_recognition;
  }
};

using CheckedRouteFn = bool (*)(std::string_view method, std::string_view path);
BrowserPermissionRows BrowserOwnedPermissionRows(CheckedRouteFn is_checked);
PermissionWords MergePermissionWords(PermissionWords desktop,
                                     const PermissionWords& browser,
                                     BrowserPermissionRows browser_rows);

// The Desktop provider's bounded, successful JSON response. The gateway
// forwards the original admitted request and copies only known status words.
std::optional<PermissionWords> ParseDesktopPermissionReply(
    std::string_view response);

// Group 1 only. nullopt for every other method and path, including the
// routes that stay forwarded for the whole lane. The checked set does not
// call this until C1's end-of-dev test for the path has passed.
std::optional<RouteReply> ReplyForRoute(
    std::string_view method,
    std::string_view path,
    bool peer_is_loopback,
    const std::optional<settings::RouteSettings>& settings,
    const PermissionWords& permissions);

// POST /host/app/open. nullopt for every other method and path.
// `open` runs on the gateway accept thread. ServeChecked passes
// OpenRegisteredAppPath. kPosted answers 200 {"ok":true}, kRefused 400
// with the fixed body {"error":"refused","ok":false}, and kShellAbsent
// 503. The route stays out of kCheckedRoutes until C1 checks it in.
using OpenAppPathFn = AppOpenResult (*)(std::string_view path);
std::optional<RouteReply> ReplyForAppOpen(std::string_view method,
                                          std::string_view path,
                                          std::string_view body,
                                          OpenAppPathFn open);

// POST /host/app/pending-approvals with {"count": 0..1000000}: the number of
// approvals waiting, for the shell's tray and notification (P7-linux). nullopt
// for every other method and path. `report` runs on the gateway accept
// thread. Replies as ReplyForAppOpen does: 200 {"ok":true}, 400 for a bad
// body, 503 with no shell. The route stays out of kCheckedRoutes until C1
// checks it in, like /host/app/open.
using ReportPendingApprovalsFn = AppOpenResult (*)(unsigned int count);
std::optional<RouteReply> ReplyForPendingApprovals(
    std::string_view method,
    std::string_view path,
    std::string_view body,
    ReportPendingApprovalsFn report);

// Quiet probes for rows with a browser capture or query duty.
PermissionWords ReadBrowserPermissionWords(BrowserPermissionRows rows);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_HOST_ROUTES_H_
