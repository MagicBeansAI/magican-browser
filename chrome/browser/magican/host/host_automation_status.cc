// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_automation_status.h"

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/json/json_writer.h"
#include "base/values.h"
#include "chrome/browser/magican/host/forward_table.h"
#include "chrome/browser/magican/host/host_group4.h"
#include "chrome/browser/magican/host/host_routes.h"
#include "chrome/browser/magican/os/browser_accessibility_control_mac.h"
#include "components/version_info/version_info.h"

namespace magican::host {
namespace {

constexpr char kScreenCapture[] = "/usr/sbin/screencapture";
constexpr char kOsascript[] = "/usr/bin/osascript";

bool IsFile(const char* path) {
  base::File::Info info;
  return base::GetFileInfo(base::FilePath(path), &info) && !info.is_directory;
}

base::Value OptionalBool(const std::optional<bool>& value) {
  return value ? base::Value(*value) : base::Value();
}

base::Value OptionalString(const std::optional<std::string>& value) {
  return value ? base::Value(*value) : base::Value();
}

base::DictValue GrantRow(const AutomationGrant& grant) {
  base::DictValue row;
  row.Set("permitted", OptionalBool(grant.permitted));
  row.Set("reason", OptionalString(grant.reason));
  return row;
}

}  // namespace

AutomationGrant AccessibilityStatus(std::string_view platform, bool trusted) {
  if (platform != "macos") {
    return {std::nullopt,
            "not applicable: Accessibility is a macOS permission"};
  }
  if (trusted) {
    return {true, std::nullopt};
  }
  return {false,
          "this app is not trusted for Accessibility: System Events "
          "keystrokes and clicks fail (error 1002) until it is enabled in "
          "System Settings → Privacy & Security → Accessibility; re-signing "
          "the app resets the grant"};
}

std::string AutomationStatusBody(const AutomationStatusFacts& facts) {
  const bool apple_events_ok = facts.apple_events.permitted.value_or(false);
  const bool native_automation_available =
      facts.platform == "macos" && facts.screen_capture && apple_events_ok;
  base::DictValue body;
  body.Set("available", facts.cua_available || native_automation_available);
  body.Set("native_automation_available", native_automation_available);
  body.Set("screen_capture", facts.screen_capture);
  body.Set("applescript", facts.osascript_present);
  body.Set("reminders_available",
           facts.platform == "macos" && facts.reminders_available);
  body.Set("apple_events", GrantRow(facts.apple_events));
  body.Set("accessibility", GrantRow(facts.accessibility));
  body.Set("cua_driver", facts.cua_driver);
  body.Set("cua_available", facts.cua_available);
  body.Set("platform", facts.platform);
  // Magician's GET /health passes this on as `versions.desktop`.
  body.Set("version", facts.version);
  return base::WriteJson(body).value_or("{}");
}

std::optional<RouteReply> ReplyForAutomationStatus(std::string_view method,
                                                   std::string_view path) {
  if (method != "GET" || path != "/host/automation/status") {
    return std::nullopt;
  }
  AutomationStatusFacts facts;
  facts.platform = "macos";
  facts.screen_capture =
      IsCheckedHostRoute("POST", "/host/screen/capture") &&
      IsFile(kScreenCapture);
  facts.osascript_present =
      IsCheckedHostRoute("POST", "/host/applescript") && IsFile(kOsascript);
  // Report the installed Reminders operation without requesting Automation
  // consent. The approved create call is what may bring up the system prompt.
  facts.reminders_available =
      IsCheckedHostRoute("POST", "/host/reminders/create") &&
      IsFile(kOsascript);
  facts.cua_driver = ResolveHostCuaDriver().has_value();
  facts.cua_available =
      facts.cua_driver && IsCheckedHostRoute("POST", "/host/ax/status");
  if (facts.osascript_present) {
    facts.apple_events.permitted =
        ReadMacAppleEventsPermission("com.apple.reminders");
  }
  if (!facts.apple_events.permitted.value_or(false)) {
    facts.apple_events.reason = facts.osascript_present
                                     ? "Reminders Automation grant unavailable"
                                     : "AppleScript host route unavailable";
  }
  // Reported, not gating: scripts that send no input still run without it.
  const auto trust = os::BrowserAccessibilityControl().ReadTrust();
  facts.accessibility = AccessibilityStatus(
      facts.platform,
      trust.has_value() && *trust == os::PermissionGrant::kGranted);
  facts.version = std::string(version_info::GetVersionNumber());
  return RouteReply{.body = AutomationStatusBody(facts)};
}

}  // namespace magican::host
