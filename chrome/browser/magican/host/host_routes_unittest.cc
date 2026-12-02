// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/values.h"
#include "chrome/browser/magican/host/app_open_bridge.h"
#include "chrome/browser/magican/host/forward_table.h"
#include "chrome/browser/magican/host/host_routes.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::host {
namespace {

std::optional<base::DictValue> ReadObject(std::string_view json) {
  return base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
}

std::optional<base::ListValue> ReadList(std::string_view json) {
  return base::JSONReader::ReadList(json, base::JSON_PARSE_RFC);
}

std::optional<RouteReply> Reply(std::string_view method,
                                std::string_view path,
                                const settings::RouteSettings& settings,
                                const PermissionWords& words,
                                bool loopback) {
  return ReplyForRoute(method, path, loopback, settings, words);
}

TEST(HostRoutesTest, HealthIsOneStatusField) {
  const std::optional<RouteReply> reply =
      Reply("GET", "/health", {}, {}, true);
  ASSERT_TRUE(reply);
  EXPECT_EQ(200, reply->status);
  EXPECT_EQ("OK", reply->reason);
  const std::optional<base::DictValue> body = ReadObject(reply->body);
  ASSERT_TRUE(body);
  EXPECT_EQ(body->size(), 1u);
  EXPECT_EQ(*body->FindString("status"), "ok");
}

TEST(HostRoutesTest, RuntimeAndStatusUseDesktopDefaults) {
  const settings::RouteSettings settings =
      settings::ReadRouteSettings("");
  const std::optional<RouteReply> runtime =
      Reply("GET", "/host/runtime/endpoints", settings, {}, true);
  ASSERT_TRUE(runtime);
  const std::optional<base::DictValue> endpoints = ReadObject(runtime->body);
  ASSERT_TRUE(endpoints);
  EXPECT_EQ(endpoints->FindInt("schemaVersion").value_or(0), 1);
  EXPECT_EQ(*endpoints->FindString("magicianApiBase"),
            "http://127.0.0.1:3002/api/magician/v2");
  EXPECT_EQ(*endpoints->FindString("magicianHealthUrl"),
            "http://127.0.0.1:3002/health");
  EXPECT_EQ(*endpoints->FindString("magicutorApiBase"),
            "http://127.0.0.1:3003");
  EXPECT_EQ(*endpoints->FindString("magicutorBridgeUrl"),
            "ws://127.0.0.1:3003/bridge/native");

  const std::optional<RouteReply> status =
      Reply("GET", "/host/status", settings, {}, true);
  const std::optional<RouteReply> presence =
      Reply("GET", "/host/presence/status", settings, {}, true);
  ASSERT_TRUE(status);
  ASSERT_TRUE(presence);
  EXPECT_EQ(status->body, presence->body);
  const std::optional<base::DictValue> status_body = ReadObject(status->body);
  ASSERT_TRUE(status_body);
  const base::DictValue* gateway = status_body->FindDict("gateway");
  ASSERT_TRUE(gateway);
  EXPECT_TRUE(gateway->FindBool("enabled").value_or(false));
  EXPECT_EQ(*gateway->FindString("bind_host"), "127.0.0.1");
  EXPECT_EQ(gateway->FindInt("port").value_or(0), 3017);
  EXPECT_EQ(*gateway->FindString("local_url"), "http://127.0.0.1:3017");
  EXPECT_EQ(*gateway->FindString("runtime_url"), "http://127.0.0.1:3017");
  EXPECT_EQ(*gateway->FindString("ui_url"), "http://127.0.0.1:5173");
  EXPECT_EQ(*gateway->FindString("app_url"), "http://127.0.0.1:5173/home");
}

TEST(HostRoutesTest, SettingsOverrideEngineAndAppUrl) {
  constexpr std::string_view kDocument = R"(
[network]
magician_port = 4102
magicutor_port = 4103
engine_base_url = "https://notes.example/"
[host_gateway]
enabled = false
bind_host = ""
ui_url = "http://127.0.0.1:5173/home"
runtime_url = "http://10.0.0.8:3017"
local_url = "http://10.0.0.8:3017"
[api_keys]
openai = "present"
)";
  const settings::RouteSettings settings =
      settings::ReadRouteSettings(kDocument);
  EXPECT_EQ(settings.magician_port, 4102);
  EXPECT_FALSE(settings.gateway_enabled);
  EXPECT_TRUE(settings.bind_host.empty());
  const std::optional<RouteReply> runtime =
      Reply("GET", "/host/runtime/endpoints", settings, {}, true);
  ASSERT_TRUE(runtime);
  const std::optional<base::DictValue> endpoints = ReadObject(runtime->body);
  ASSERT_TRUE(endpoints);
  EXPECT_EQ(*endpoints->FindString("magicianApiBase"),
            "https://notes.example/api/magician/v2");
  EXPECT_EQ(*endpoints->FindString("magicianHealthUrl"),
            "https://notes.example/health");
  EXPECT_EQ(*endpoints->FindString("magicutorApiBase"),
            "http://127.0.0.1:4103");
  EXPECT_EQ(*endpoints->FindString("magicutorBridgeUrl"),
            "ws://127.0.0.1:4103/bridge/native");
  EXPECT_EQ(runtime->body.find("present"), std::string::npos);

  const std::optional<base::DictValue> status =
      ReadObject(Reply("GET", "/host/status", settings, {}, true)->body);
  ASSERT_TRUE(status);
  const base::DictValue* gateway = status->FindDict("gateway");
  ASSERT_TRUE(gateway);
  EXPECT_FALSE(gateway->FindBool("enabled").value_or(true));
  EXPECT_TRUE(gateway->FindString("bind_host")->empty());
  EXPECT_EQ(*gateway->FindString("ui_url"), "http://127.0.0.1:5173/home");
  EXPECT_EQ(*gateway->FindString("app_url"), "http://127.0.0.1:5173/home");
  EXPECT_EQ(*gateway->FindString("runtime_url"), "http://10.0.0.8:3017");
}

TEST(HostRoutesTest, AppUrlStripsOneDefaultSuffix) {
  settings::RouteSettings today;
  today.ui_url = "http://127.0.0.1:5173/today/";
  EXPECT_EQ(*ReadObject(Reply("GET", "/host/status", today, {}, true)->body)
                 ->FindDict("gateway")
                 ->FindString("app_url"),
            "http://127.0.0.1:5173/home");
  settings::RouteSettings desk;
  desk.ui_url = "http://127.0.0.1:5173/desk";
  EXPECT_EQ(*ReadObject(Reply("GET", "/host/status", desk, {}, true)->body)
                 ->FindDict("gateway")
                 ->FindString("app_url"),
            "http://127.0.0.1:5173/home");
  settings::RouteSettings empty;
  empty.ui_url = "";
  const std::optional<base::DictValue> status =
      ReadObject(Reply("GET", "/host/status", empty, {}, true)->body);
  ASSERT_TRUE(status);
  const base::DictValue* gateway = status->FindDict("gateway");
  ASSERT_TRUE(gateway);
  EXPECT_TRUE(gateway->FindString("ui_url")->empty());
  EXPECT_EQ(*gateway->FindString("app_url"), "http://127.0.0.1:5173/home");
}

TEST(HostRoutesTest, BadSettingsKeepDefaults) {
  EXPECT_EQ(settings::ReadRouteSettings("=\n").magician_port, 3002);
  EXPECT_EQ(settings::ReadRouteSettings(
                "[network]\nmagician_port = 4102\nmagician_port = 4103\n")
                .magician_port,
            3002);
  EXPECT_EQ(settings::ReadRouteSettings(
                "network = { magician_port = 4102 }\n")
                .magician_port,
            3002);
  EXPECT_EQ(settings::ReadRouteSettings("[network]\nmagician_port = 0\n")
                .magician_port,
            3002);
  EXPECT_EQ(settings::ReadRouteSettings("[network]\nmagician_port = 08080\n")
                .magician_port,
            3002);
  EXPECT_EQ(
      settings::ReadRouteSettings("[network]\nmagician_port = 65536\n")
          .magician_port,
      3002);
  const std::string huge(settings::kMaxSettingsDocumentBytes + 1, 'a');
  EXPECT_EQ(settings::ReadRouteSettings(huge).gateway_port, 3017);
  EXPECT_TRUE(settings::ReadRouteSettings(
                  "[api_keys.openai]\nsecret = \"x\"\n")
                  .engine_base_url.empty());
}

TEST(HostRoutesTest, PermissionsKeepDesktopOrderAndClampWords) {
  PermissionWords words;
  words.microphone = "granted";
  words.input_monitoring = "missing";
  words.accessibility = "granted";
  words.speech_recognition = "unknown";
  words.full_disk_access = "nope";
  words.automation_messages = "missing";
  words.screen_recording = "granted";
  words.cua_driver = "unknown";
  const std::optional<RouteReply> reply =
      Reply("GET", "/host/permissions/status", {}, words, true);
  ASSERT_TRUE(reply);
  EXPECT_EQ(200, reply->status);
  const std::optional<base::ListValue> rows = ReadList(reply->body);
  ASSERT_TRUE(rows);
  ASSERT_EQ(rows->size(), 8u);
  constexpr const char* kKeys[] = {
      "microphone",        "input_monitoring", "accessibility",
      "speech_recognition", "full_disk_access", "automation_messages",
      "screen_recording",  "cua_driver"};
  constexpr const char* kStates[] = {
      "granted", "missing", "granted", "unknown",
      "unknown", "missing", "granted", "unknown"};
  for (size_t i = 0; i < 8; ++i) {
    const base::DictValue& row = (*rows)[i].GetDict();
    EXPECT_EQ(*row.FindString("key"), kKeys[i]);
    EXPECT_EQ(*row.FindString("state"), kStates[i]);
  }
}

TEST(HostRoutesTest, PermissionsRejectANonLoopbackPeer) {
  PermissionWords words;
  words.microphone = "granted";
  const std::optional<RouteReply> reply =
      Reply("GET", "/host/permissions/status", {}, words, false);
  ASSERT_TRUE(reply);
  EXPECT_EQ(403, reply->status);
  EXPECT_EQ("Forbidden", reply->reason);
  const std::optional<base::DictValue> body = ReadObject(reply->body);
  ASSERT_TRUE(body);
  EXPECT_FALSE(body->FindBool("ok").value_or(true));
  EXPECT_EQ(*body->FindString("error"),
            "Permission status is available to local setup only");
  EXPECT_EQ(reply->body.find("microphone"), std::string::npos);
}

TEST(HostRoutesTest, OtherRoutesStayOutOfThisGroup) {
  for (const auto& [method, path] : {
           std::pair{"POST", "/health"},
           std::pair{"POST", "/host/speech/transcribe"},
           std::pair{"POST", "/host/speech/synthesize"},
           std::pair{"GET", "/host/speech/status"},
           std::pair{"POST", "/host/overlay/draw"},
           std::pair{"POST", "/host/overlay/status"},
           std::pair{"POST", "/host/contextual-assist/open"},
           std::pair{"POST", "/host/ui/android-observation"},
           std::pair{"GET", "/host/presence/start"},
           std::pair{"GET", "/host/presence/stop"},
           std::pair{"GET", "/host/presence/restart"},
           std::pair{"GET", "/health/"},
           std::pair{"POST", "/host/app/open"},
       }) {
    EXPECT_FALSE(Reply(method, path, {}, {}, true).has_value());
  }
  EXPECT_FALSE(IsCheckedHostRoute("POST", "/host/app/open"));
  for (const char* path : {"/health", "/host/permissions/status",
                           "/host/runtime/endpoints", "/host/status",
                           "/host/presence/status"}) {
    EXPECT_FALSE(IsCheckedHostRoute("GET", path));
  }
}

struct AppOpenCapture {
  int calls = 0;
  AppOpenResult result = AppOpenResult::kPosted;
  std::string path;
};

AppOpenCapture* g_app_open = nullptr;

AppOpenResult CaptureAppOpen(std::string_view path) {
  if (!g_app_open) {
    return AppOpenResult::kShellAbsent;
  }
  ++g_app_open->calls;
  g_app_open->path.assign(path.data(), path.size());
  return g_app_open->result;
}

class AppOpenGuard {
 public:
  AppOpenGuard() { g_app_open = &capture; }
  ~AppOpenGuard() { g_app_open = nullptr; }
  AppOpenCapture capture;
};

TEST(HostRoutesTest, AppOpenPostsTheTrimmedPath) {
  AppOpenGuard guard;
  const std::optional<RouteReply> reply = ReplyForAppOpen(
      "POST", "/host/app/open",
      R"({"path":"  /attention?attention_item=pause-1  ","extra":1})",
      &CaptureAppOpen);
  ASSERT_TRUE(reply);
  EXPECT_EQ(200, reply->status);
  EXPECT_EQ("OK", reply->reason);
  const std::optional<base::DictValue> body = ReadObject(reply->body);
  ASSERT_TRUE(body);
  EXPECT_TRUE(body->FindBool("ok").value_or(false));
  EXPECT_EQ(body->size(), 1u);
  EXPECT_EQ(guard.capture.calls, 1);
  EXPECT_EQ(guard.capture.path, "/attention?attention_item=pause-1");
}

TEST(HostRoutesTest, AppOpenRejectsAnEmptyOrHiddenPath) {
  AppOpenGuard guard;
  const std::optional<RouteReply> empty = ReplyForAppOpen(
      "POST", "/host/app/open", R"({"path":"   "})", &CaptureAppOpen);
  ASSERT_TRUE(empty);
  EXPECT_EQ(400, empty->status);
  EXPECT_EQ(*ReadObject(empty->body)->FindString("error"), "empty path");
  EXPECT_EQ(guard.capture.calls, 0);

  const std::optional<RouteReply> broken = ReplyForAppOpen(
      "POST", "/host/app/open", R"({"path":"/home\nbad"})", &CaptureAppOpen);
  ASSERT_TRUE(broken);
  EXPECT_EQ(400, broken->status);
  EXPECT_EQ(*ReadObject(broken->body)->FindString("error"),
            "invalid app-open payload");
  EXPECT_EQ(guard.capture.calls, 0);

  const std::optional<RouteReply> missing = ReplyForAppOpen(
      "POST", "/host/app/open", R"({})", &CaptureAppOpen);
  ASSERT_TRUE(missing);
  EXPECT_EQ(400, missing->status);
  EXPECT_EQ(guard.capture.calls, 0);

  const std::string huge =
      std::string(R"({"path":")") + std::string(2049, 'a') + "\"}";
  const std::optional<RouteReply> over = ReplyForAppOpen(
      "POST", "/host/app/open", huge, &CaptureAppOpen);
  ASSERT_TRUE(over);
  EXPECT_EQ(400, over->status);
  EXPECT_EQ(guard.capture.calls, 0);
}

TEST(HostRoutesTest, AppOpenDoesNotClaimSuccessWithoutAShell) {
  AppOpenGuard guard;
  guard.capture.result = AppOpenResult::kShellAbsent;
  const std::optional<RouteReply> reply = ReplyForAppOpen(
      "POST", "/host/app/open", R"({"path":"/home"})", &CaptureAppOpen);
  ASSERT_TRUE(reply);
  EXPECT_EQ(503, reply->status);
  EXPECT_EQ("Service Unavailable", reply->reason);
  EXPECT_EQ(*ReadObject(reply->body)->FindString("error"),
            "The attention shell is not running");
  EXPECT_FALSE(ReadObject(reply->body)->FindBool("ok").value_or(true));
  EXPECT_EQ(guard.capture.calls, 1);

  EXPECT_FALSE(
      ReplyForAppOpen("GET", "/host/app/open", R"({"path":"/home"})",
                      &CaptureAppOpen)
          .has_value());
  EXPECT_FALSE(IsCheckedHostRoute("POST", "/host/app/open"));
}

TEST(HostRoutesTest, AppOpenAnswersARefusedPathWithAFixedBody) {
  AppOpenGuard guard;
  guard.capture.result = AppOpenResult::kRefused;
  for (const char* request :
       {R"({"path":"https://example.com/"})", R"({"path":"//evil/x"})",
        R"({"path":"/attention?attention_item=private-item"})"}) {
    const std::optional<RouteReply> reply =
        ReplyForAppOpen("POST", "/host/app/open", request, &CaptureAppOpen);
    ASSERT_TRUE(reply);
    EXPECT_EQ(400, reply->status);
    EXPECT_EQ("Bad Request", reply->reason);
    // The same bytes whatever the path, and nothing that echoes it.
    EXPECT_EQ(R"({"error":"refused","ok":false})", reply->body);
  }
  EXPECT_EQ(guard.capture.calls, 3);
}

// Clears a handler a failed assertion would otherwise leave installed.
class OpenHandlerClear {
 public:
  OpenHandlerClear() { SetOpenAppPathHandler({}); }
  ~OpenHandlerClear() { SetOpenAppPathHandler({}); }
};

TEST(HostRoutesTest, AppOpenUsesTheStandInUntilTheShellRegisters) {
  [[maybe_unused]] OpenHandlerClear clear;
  EXPECT_EQ(AppOpenResult::kShellAbsent, OpenRegisteredAppPath("/home"));
  const std::optional<RouteReply> absent = ReplyForAppOpen(
      "POST", "/host/app/open", R"({"path":"/home"})",
      &OpenRegisteredAppPath);
  ASSERT_TRUE(absent);
  EXPECT_EQ(503, absent->status);
  EXPECT_EQ(*ReadObject(absent->body)->FindString("error"),
            "The attention shell is not running");

  AppOpenGuard guard;
  SetOpenAppPathHandler(base::BindRepeating(&CaptureAppOpen));
  const std::optional<RouteReply> reply = ReplyForAppOpen(
      "POST", "/host/app/open", R"({"path":"  /home  "})",
      &OpenRegisteredAppPath);
  ASSERT_TRUE(reply);
  EXPECT_EQ(200, reply->status);
  EXPECT_EQ(guard.capture.calls, 1);
  EXPECT_EQ(guard.capture.path, "/home");

  guard.capture.result = AppOpenResult::kRefused;
  const std::optional<RouteReply> refused = ReplyForAppOpen(
      "POST", "/host/app/open", R"({"path":"https://example.com/"})",
      &OpenRegisteredAppPath);
  ASSERT_TRUE(refused);
  EXPECT_EQ(400, refused->status);
  EXPECT_EQ(R"({"error":"refused","ok":false})", refused->body);
  EXPECT_EQ(guard.capture.calls, 2);

  SetOpenAppPathHandler({});
  const std::optional<RouteReply> cleared = ReplyForAppOpen(
      "POST", "/host/app/open", R"({"path":"/home"})",
      &OpenRegisteredAppPath);
  ASSERT_TRUE(cleared);
  EXPECT_EQ(503, cleared->status);
  EXPECT_EQ(guard.capture.calls, 2);
}

}  // namespace
}  // namespace magican::host
