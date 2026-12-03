// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_routes_linux.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/json/json_reader.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/host/host_routes.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::host {
namespace {

std::optional<base::DictValue> ReadObject(std::string_view body) {
  return base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
}

void ExpectUnsupported(const RouteReply& reply) {
  EXPECT_EQ(501, reply.status);
  EXPECT_EQ("Not Implemented", reply.reason);
  const std::optional<base::DictValue> body = ReadObject(reply.body);
  ASSERT_TRUE(body);
  EXPECT_EQ(false, body->FindBool("ok"));
  EXPECT_EQ("not available on Linux", *body->FindString("error"));
}

TEST(MagicanHostLinuxTest, ForwardTableRoutesAnswer501) {
  // Routes Tauri serves on macOS, each without a Linux handler.
  constexpr std::pair<std::string_view, std::string_view> kRoutes[] = {
      {"POST", "/host/applescript"},
      {"POST", "/host/imessage/query"},
      {"POST", "/host/reminders/create"},
      {"POST", "/host/speech/transcribe"},
      {"POST", "/host/speech/synthesize"},
      {"POST", "/host/overlay/draw"},
      {"POST", "/host/contextual-assist/open"},
      {"POST", "/host/apps/macos/action"},
      {"POST", "/host/ui/android-observation"},
      {"GET", "/host/presence/start"},
      {"GET", "/no/such/route"},
  };
  for (const auto& [method, path] : kRoutes) {
    SCOPED_TRACE(path);
    ExpectUnsupported(ReplyForLinuxHost(method, path, "{}", -1));
  }
}

TEST(MagicanHostLinuxTest, MessagesStatusIsUnsupported) {
  const RouteReply reply =
      ReplyForLinuxHost("GET", "/host/imessage/status", "", -1);
  EXPECT_EQ(200, reply.status);
  const std::optional<base::DictValue> body = ReadObject(reply.body);
  ASSERT_TRUE(body);
  ASSERT_TRUE(body->Find("readable"));
  EXPECT_TRUE(body->Find("readable")->is_none());
  EXPECT_EQ(false, body->FindBool("supported"));
}

TEST(MagicanHostLinuxTest, SpeechStatusIsUnavailableWithoutAHelperPath) {
  const RouteReply reply =
      ReplyForLinuxHost("GET", "/host/speech/status", "", -1);
  EXPECT_EQ(200, reply.status);
  const std::optional<base::DictValue> body = ReadObject(reply.body);
  ASSERT_TRUE(body);
  EXPECT_EQ(false, body->FindBool("available"));
  EXPECT_EQ(false, body->FindBool("stt_available"));
  EXPECT_EQ(false, body->FindBool("tts_available"));
  EXPECT_FALSE(body->Find("helper_path"));
  ASSERT_TRUE(body->FindList("voices"));
  EXPECT_TRUE(body->FindList("voices")->empty());
}

TEST(MagicanHostLinuxTest, AutomationStatusFollowsTheDesktopContract) {
  const std::optional<base::DictValue> body =
      ReadObject(LinuxAutomationStatusBody(true, true, true, "1.2.3.4"));
  ASSERT_TRUE(body);
  EXPECT_EQ("linux", *body->FindString("platform"));
  EXPECT_EQ(false, body->FindBool("applescript"));
  EXPECT_EQ(false, body->FindBool("native_automation_available"));
  EXPECT_EQ(true, body->FindBool("screen_capture"));
  EXPECT_EQ(true, body->FindBool("cua_driver"));
  EXPECT_EQ(true, body->FindBool("cua_available"));
  EXPECT_EQ(true, body->FindBool("available"));
  EXPECT_EQ("1.2.3.4", *body->FindString("version"));
  const base::DictValue* accessibility = body->FindDict("accessibility");
  ASSERT_TRUE(accessibility);
  ASSERT_TRUE(accessibility->Find("permitted"));
  EXPECT_TRUE(accessibility->Find("permitted")->is_none());
  const base::DictValue* apple_events = body->FindDict("apple_events");
  ASSERT_TRUE(apple_events);
  EXPECT_EQ(false, apple_events->FindBool("permitted"));

  // A driver without a desktop session is not available.
  const std::optional<base::DictValue> headless =
      ReadObject(LinuxAutomationStatusBody(true, false, false, "1"));
  ASSERT_TRUE(headless);
  EXPECT_EQ(true, headless->FindBool("cua_driver"));
  EXPECT_EQ(false, headless->FindBool("cua_available"));
  EXPECT_EQ(false, headless->FindBool("available"));
}

TEST(MagicanHostLinuxTest, PermissionWords) {
  const os::OsResult<os::PermissionGrant> unsupported =
      base::unexpected(os::OsFailure{os::OsError::kUnsupported, {}});
  const PermissionWords words = LinuxPermissionWordsFor(
      os::PermissionGrant::kGranted, unsupported, os::PermissionGrant::kMissing,
      os::PermissionGrant::kUnknown, /*cua_driver=*/true,
      /*desktop_session=*/true);
  EXPECT_EQ("granted", words.microphone);
  EXPECT_EQ("unknown", words.input_monitoring);
  EXPECT_EQ("missing", words.accessibility);
  EXPECT_EQ("unknown", words.screen_recording);
  EXPECT_EQ("unknown", words.cua_driver);
  EXPECT_EQ("unknown", words.speech_recognition);
  EXPECT_EQ("unknown", words.full_disk_access);
  EXPECT_EQ("unknown", words.automation_messages);

  EXPECT_EQ("missing",
            LinuxPermissionWordsFor(unsupported, unsupported, unsupported,
                                    unsupported, true, false)
                .cua_driver);
  EXPECT_EQ("missing",
            LinuxPermissionWordsFor(unsupported, unsupported, unsupported,
                                    unsupported, false, true)
                .cua_driver);
}

TEST(MagicanHostLinuxTest, StatusNamesTheLinuxPlatform) {
  const std::optional<RouteReply> reply =
      ReplyForRoute("GET", "/host/status", true, settings::RouteSettings(), {});
  ASSERT_TRUE(reply);
  const std::optional<base::DictValue> body = ReadObject(reply->body);
  ASSERT_TRUE(body);
  EXPECT_EQ("linux", *body->FindString("platform"));
  EXPECT_TRUE(body->FindDict("gateway"));
}

}  // namespace
}  // namespace magican::host
