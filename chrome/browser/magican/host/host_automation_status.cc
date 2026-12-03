// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_automation_status.h"

#include <utility>

#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/host/host_group4.h"
#include "chrome/browser/magican/os/browser_accessibility_control_mac.h"
#include "components/version_info/version_info.h"

namespace magican::host {
namespace {

constexpr char kScreenCapture[] = "/usr/sbin/screencapture";
constexpr char kOsascript[] = "/usr/bin/osascript";
// Read-only: it reads the app's name and creates nothing. On a first run it
// may raise the Automation prompt, which is what writes the TCC grant.
constexpr char kAppleEventsProbe[] = R"(Application("Reminders").name())";
constexpr auto kAppleEventsTimeout = base::Seconds(10);
constexpr char kProbeTimedOut[] = "Host command timed out";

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

AutomationGrant ProbeAppleEvents(int wake_fd) {
  if (!IsFile(kOsascript)) {
    return {false, "/usr/bin/osascript is missing"};
  }
  base::CommandLine command(base::FilePath(kOsascript));
  command.AppendArg("-l");
  command.AppendArg("JavaScript");
  command.AppendArg("-e");
  command.AppendArg(kAppleEventsProbe);
  return AppleEventsFromProbe(
      RunHostCommand(command, kAppleEventsTimeout, wake_fd));
}

}  // namespace

AutomationGrant AppleEventsFromProbe(
    const base::expected<HostCommandResult, std::string>& probe) {
  if (!probe.has_value()) {
    if (probe.error() == kProbeTimedOut) {
      return {false, "Apple Events probe timed out after 10s"};
    }
    return {false, base::StrCat({"failed to run the Apple Events probe: ",
                                 probe.error()})};
  }
  if (probe->exit_code == 0) {
    return {true, std::nullopt};
  }
  // -1743 is errAEEventNotPermitted: denied, or never granted because the
  // prompt could not be shown.
  if (probe->stderr_text.find("-1743") != std::string::npos) {
    return {false,
            "not permitted to control Reminders (-1743): grant Automation "
            "access, and check the app is signed with the apple-events "
            "entitlement and an NSAppleEventsUsageDescription"};
  }
  // Match the legacy lossy conversion of subprocess output.
  const std::string text =
      base::IsStringUTF8(probe->stderr_text)
          ? probe->stderr_text
          : base::UTF16ToUTF8(base::UTF8ToUTF16(probe->stderr_text));
  return {false, std::string(base::TrimWhitespaceASCII(text, base::TRIM_ALL))};
}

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
                                                   std::string_view path,
                                                   int wake_fd) {
  if (method != "GET" || path != "/host/automation/status") {
    return std::nullopt;
  }
  AutomationStatusFacts facts;
  // The host target is macOS only (BUILD.gn asserts is_mac). A macOS login
  // session is always a desktop session.
  facts.platform = "macos";
  facts.screen_capture = IsFile(kScreenCapture);
  facts.osascript_present = IsFile(kOsascript);
  facts.cua_driver = ResolveHostCuaDriver().has_value();
  facts.cua_available = facts.cua_driver;
  facts.apple_events = ProbeAppleEvents(wake_fd);
  // Reported, not gating: scripts that send no input still run without it.
  const auto trust = os::BrowserAccessibilityControl().ReadTrust();
  facts.accessibility = AccessibilityStatus(
      facts.platform,
      trust.has_value() && *trust == os::PermissionGrant::kGranted);
  facts.version = std::string(version_info::GetVersionNumber());
  return RouteReply{.body = AutomationStatusBody(facts)};
}

}  // namespace magican::host
