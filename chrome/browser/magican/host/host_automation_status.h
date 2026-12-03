// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_HOST_AUTOMATION_STATUS_H_
#define CHROME_BROWSER_MAGICAN_HOST_HOST_AUTOMATION_STATUS_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/types/expected.h"
#include "chrome/browser/magican/host/host_route_process.h"
#include "chrome/browser/magican/host/native_route_reply.h"

namespace magican::host {

// One `{permitted, reason}` row. A null `permitted` means "not applicable",
// and a null `reason` means there is nothing to explain.
struct AutomationGrant {
  std::optional<bool> permitted;
  std::optional<std::string> reason;
};

// Everything GET /host/automation/status reports. Desktop's
// automation_status() (host_gateway.rs:1421-1468) reads the same facts.
struct AutomationStatusFacts {
  std::string platform;
  bool screen_capture = false;
  bool osascript_present = false;
  bool cua_driver = false;
  bool cua_available = false;
  AutomationGrant apple_events;
  AutomationGrant accessibility;
  std::string version;
};

// The Apple Events row for one run of the read-only Reminders probe.
AutomationGrant AppleEventsFromProbe(
    const base::expected<HostCommandResult, std::string>& probe);

// The Accessibility row. Only macOS has a per-app grant to report.
AutomationGrant AccessibilityStatus(std::string_view platform, bool trusted);

// Desktop's JSON object, field for field. `available` accepts a usable
// CuaDriver session, or the native macOS screen and Apple Events route.
std::string AutomationStatusBody(const AutomationStatusFacts& facts);

// GET /host/automation/status. nullopt for every other method and path.
// The probes run on the gateway worker and report this browser's own TCC
// grants, which is the identity that runs the automation once the route is
// checked in. The route stays out of kCheckedRoutes until P2-12.
std::optional<RouteReply> ReplyForAutomationStatus(std::string_view method,
                                                   std::string_view path,
                                                   int wake_fd = -1);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_HOST_AUTOMATION_STATUS_H_
