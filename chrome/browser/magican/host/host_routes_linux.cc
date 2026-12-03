// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_routes_linux.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/environment.h"
#include "base/json/json_writer.h"
#include "base/values.h"
#include "base/version_info/version_info.h"
#include "chrome/browser/magican/host/host_group4.h"
#include "chrome/browser/magican/host/host_screen_capture.h"
#include "chrome/browser/magican/os/linux/accessibility_control_linux.h"
#include "chrome/browser/magican/os/linux/capture_linux.h"
#include "chrome/browser/magican/os/linux/permission_status_linux.h"

namespace magican::host {

namespace {

std::string Word(const os::OsResult<os::PermissionGrant>& grant) {
  if (!grant.has_value()) {
    return "unknown";
  }
  switch (*grant) {
    case os::PermissionGrant::kGranted:
      return "granted";
    case os::PermissionGrant::kMissing:
      return "missing";
    case os::PermissionGrant::kUnknown:
      return "unknown";
  }
  return "unknown";
}

RouteReply Ok(const base::DictValue& body) {
  return RouteReply{.body = base::WriteJson(body).value_or("{}")};
}

// The macOS SpeechDisabled shape without helper_path and helper_exists:
// Linux has no OS on-device speech and no helper bundle.
RouteReply SpeechStatusReply() {
  return Ok(base::DictValue()
                .Set("available", false)
                .Set("stt_available", false)
                .Set("tts_available", false)
                .Set("stt_authorized", base::Value())
                .Set("stt_authorization_status", base::Value())
                .Set("reason", "on-device speech is not available on Linux")
                .Set("voices", base::ListValue()));
}

// No Messages database exists, and none is invented. Edge keeps
// messages_available false.
RouteReply MessagesStatusReply() {
  return Ok(
      base::DictValue().Set("readable", base::Value()).Set("supported", false));
}

}  // namespace

RouteReply LinuxUnsupportedReply() {
  return RouteReply{
      .status = 501,
      .reason = "Not Implemented",
      .body = R"({"error":"not available on Linux","ok":false})",
  };
}

std::string LinuxAutomationStatusBody(bool cua_driver,
                                      bool desktop_session,
                                      bool screen_capture,
                                      std::string_view version) {
  const bool cua_available = cua_driver && desktop_session;
  base::DictValue body;
  // Linux has no native lane: CuaDriver is the whole aggregate.
  body.Set("available", cua_available);
  body.Set("native_automation_available", false);
  body.Set("screen_capture", screen_capture);
  body.Set("applescript", false);
  body.Set("apple_events", base::DictValue()
                               .Set("permitted", false)
                               .Set("reason",
                                    "not applicable: Apple Events are a macOS "
                                    "feature"));
  body.Set("accessibility", base::DictValue()
                                .Set("permitted", base::Value())
                                .Set("reason",
                                     "not applicable: Accessibility is a macOS "
                                     "permission"));
  body.Set("cua_driver", cua_driver);
  body.Set("cua_available", cua_available);
  body.Set("platform", "linux");
  body.Set("version", version);
  return base::WriteJson(body).value_or("{}");
}

PermissionWords LinuxPermissionWordsFor(
    const os::OsResult<os::PermissionGrant>& microphone,
    const os::OsResult<os::PermissionGrant>& input_monitoring,
    const os::OsResult<os::PermissionGrant>& accessibility,
    const os::OsResult<os::PermissionGrant>& screen_recording,
    bool cua_driver,
    bool desktop_session) {
  PermissionWords words;
  words.microphone = Word(microphone);
  words.input_monitoring = Word(input_monitoring);
  words.accessibility = Word(accessibility);
  words.screen_recording = Word(screen_recording);
  words.cua_driver = cua_driver && desktop_session ? "unknown" : "missing";
  return words;
}

PermissionWords ReadLinuxPermissionWords() {
  const os::PermissionStatus& status = os::LinuxPermissionStatus();
  return LinuxPermissionWordsFor(
      status.Read(os::PermissionKind::kMicrophone),
      status.Read(os::PermissionKind::kInputMonitoring),
      status.Read(os::PermissionKind::kAccessibility),
      status.Read(os::PermissionKind::kScreenRecording),
      os::ResolveLinuxCuaDriver().has_value(), HasLinuxDesktopSession());
}

bool HasLinuxDesktopSession() {
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  for (const char* name : {"DISPLAY", "WAYLAND_DISPLAY"}) {
    const std::optional<std::string> value = env->GetVar(name);
    if (value && !value->empty()) {
      return true;
    }
  }
  return false;
}

RouteReply ReplyForLinuxHost(std::string_view method,
                             std::string_view path,
                             std::string_view body,
                             int wake_fd) {
  if (method == "GET" && path == "/host/automation/status") {
    return RouteReply{
        .body = LinuxAutomationStatusBody(
            os::ResolveLinuxCuaDriver().has_value(), HasLinuxDesktopSession(),
            os::LinuxCapture().Availability() == os::OsAvailability::kSupported,
            version_info::GetVersionNumber())};
  }
  // Group 3: in-process capture, since Linux has no capture command (L10).
  if (method == "POST" && path == "/host/screen/capture") {
    return ScreenCaptureRoute(os::LinuxCapture(), body, wake_fd);
  }
  // Group 4: the shared CuaDriver daemon over AT-SPI (L10).
  if (std::optional<RouteReply> ax =
          ReplyForHostGroup4(method, path, body, wake_fd)) {
    return std::move(*ax);
  }
  if (method == "GET" && path == "/host/speech/status") {
    return SpeechStatusReply();
  }
  if (method == "GET" && path == "/host/imessage/status") {
    return MessagesStatusReply();
  }
  return LinuxUnsupportedReply();
}

}  // namespace magican::host
