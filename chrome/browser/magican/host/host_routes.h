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

// Core gateway replies. nullopt for methods and paths outside this group.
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
// 503.
using OpenAppPathFn = AppOpenResult (*)(std::string_view path);
std::optional<RouteReply> ReplyForAppOpen(std::string_view method,
                                          std::string_view path,
                                          std::string_view body,
                                          OpenAppPathFn open);

// POST /host/app/pending-approvals with {"count": 0..1000000}: the number of
// approvals waiting, for the shell's tray and notification (P7-linux). nullopt
// for every other method and path. `report` runs on the gateway accept
// thread. Replies as ReplyForAppOpen does: 200 {"ok":true}, 400 for a bad
// body, 503 with no shell. The gateway dispatches it after host-token admission.
using ReportPendingApprovalsFn = AppOpenResult (*)(unsigned int count);
std::optional<RouteReply> ReplyForPendingApprovals(
    std::string_view method,
    std::string_view path,
    std::string_view body,
    ReportPendingApprovalsFn report);

// macOS only. Status reads use the browser and signed helper identities.
PermissionWords ReadMacPermissionWords();

// Probe one Apple Events grant without requesting it. nullopt means that
// the authorization state is unavailable.
std::optional<bool> ReadMacAppleEventsPermission(std::string_view bundle_id);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_HOST_ROUTES_H_
