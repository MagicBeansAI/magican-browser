// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_routes.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/values.h"
#include "chrome/browser/magican/host/app_open_bridge.h"
#include "chrome/browser/magican/host/forward_table.h"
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

std::optional<RouteReply> Reply(
    std::string_view method,
    std::string_view path,
    const std::optional<settings::RouteSettings>& settings,
    const PermissionWords& words,
    bool loopback) {
  return ReplyForRoute(method, path, loopback, settings, words);
}

TEST(HostRoutesTest, HealthIsOneStatusField) {
  const std::optional<RouteReply> reply = Reply("GET", "/health", {}, {}, true);
  ASSERT_TRUE(reply);
  EXPECT_EQ(200, reply->status);
  EXPECT_EQ("OK", reply->reason);
  const std::optional<base::DictValue> body = ReadObject(reply->body);
  ASSERT_TRUE(body);
  EXPECT_EQ(body->size(), 1u);
  EXPECT_EQ(*body->FindString("status"), "ok");
}

TEST(HostRoutesTest, RuntimeAndStatusUseDesktopDefaults) {
  const auto settings = settings::ReadRouteSettings("");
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
  EXPECT_FALSE(endpoints->contains("magicutorApiBase"));
  EXPECT_FALSE(endpoints->contains("magicutorBridgeUrl"));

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
  EXPECT_EQ(*gateway->FindString("ui_url"), "chrome-untrusted://magican-app");
  EXPECT_EQ(*gateway->FindString("app_url"), "chrome-untrusted://magican-app/home");
}

TEST(HostRoutesTest, EngineOverrideDoesNotChangePackagedUi) {
  constexpr std::string_view kDocument = R"(
[network]
magician_port = +4_102
magicutor_port = 0x1_007
engine_base_url = "https://notes.example/"
[host_gateway]
enabled = false
bind_host = "127.0.0.2"
port = 4001
ui_url = "http://127.0.0.1:5173/home"
runtime_url = "http://10.0.0.8:3017"
local_url = "http://10.0.0.8:3017"
[api_keys]
openai = "present"
)";
  const auto settings = settings::ReadRouteSettings(kDocument);
  EXPECT_EQ(settings.magician_port, 4102);
  EXPECT_FALSE(settings.gateway_enabled);
  EXPECT_EQ(settings.bind_host, "127.0.0.2");
  const std::optional<RouteReply> runtime =
      Reply("GET", "/host/runtime/endpoints", settings, {}, true);
  ASSERT_TRUE(runtime);
  const std::optional<base::DictValue> endpoints = ReadObject(runtime->body);
  ASSERT_TRUE(endpoints);
  EXPECT_EQ(*endpoints->FindString("magicianApiBase"),
            "https://notes.example/api/magician/v2");
  EXPECT_EQ(*endpoints->FindString("magicianHealthUrl"),
            "https://notes.example/health");
  EXPECT_FALSE(endpoints->contains("magicutorApiBase"));
  EXPECT_FALSE(endpoints->contains("magicutorBridgeUrl"));
  EXPECT_EQ(runtime->body.find("present"), std::string::npos);

  const std::optional<base::DictValue> status =
      ReadObject(Reply("GET", "/host/status", settings, {}, true)->body);
  ASSERT_TRUE(status);
  const base::DictValue* gateway = status->FindDict("gateway");
  ASSERT_TRUE(gateway);
  EXPECT_FALSE(gateway->FindBool("enabled").value_or(true));
  EXPECT_EQ(*gateway->FindString("bind_host"), "127.0.0.1");
  EXPECT_EQ(gateway->FindInt("port").value_or(0), 3017);
  EXPECT_EQ(*gateway->FindString("local_url"), "http://127.0.0.1:3017");
  EXPECT_EQ(*gateway->FindString("ui_url"), "chrome-untrusted://magican-app");
  EXPECT_EQ(*gateway->FindString("app_url"), "chrome-untrusted://magican-app/home");
  EXPECT_EQ(*gateway->FindString("runtime_url"), "http://10.0.0.8:3017");
}

TEST(HostRoutesTest, StoredUiUrlDoesNotSelectAppOrigin) {
  settings::RouteSettings today;
  today.ui_url = "http://127.0.0.1:5173/today/";
  EXPECT_EQ(*ReadObject(Reply("GET", "/host/status", today, {}, true)->body)
                 ->FindDict("gateway")
                 ->FindString("app_url"),
            "chrome-untrusted://magican-app/home");
  settings::RouteSettings desk;
  desk.ui_url = "http://127.0.0.1:5173/desk";
  EXPECT_EQ(*ReadObject(Reply("GET", "/host/status", desk, {}, true)->body)
                 ->FindDict("gateway")
                 ->FindString("app_url"),
            "chrome-untrusted://magican-app/home");
  const auto empty =
      settings::ReadRouteSettings("[host_gateway]\nui_url = \" \"\n");
  const std::optional<base::DictValue> status =
      ReadObject(Reply("GET", "/host/status", empty, {}, true)->body);
  ASSERT_TRUE(status);
  const base::DictValue* gateway = status->FindDict("gateway");
  ASSERT_TRUE(gateway);
  EXPECT_EQ(*gateway->FindString("ui_url"), "chrome-untrusted://magican-app");
  EXPECT_EQ(*gateway->FindString("app_url"), "chrome-untrusted://magican-app/home");
}

TEST(HostRoutesTest, BlankAndDefaultGatewayUrlsFollowBrowserListener) {
  const auto settings = settings::ReadRouteSettings(R"(
network = { magician_port = +4_102, magicutor_port = 0o10_007 }
general = { runtime_root = "/fixture/data" }
host_gateway = { bind_host = "", port = 0xF_A1, local_url = "   ", runtime_url = "http://127.0.0.1:3017", ui_url = "" }
)");
  EXPECT_EQ(settings.magician_port, 4102);
  EXPECT_EQ(settings.magicutor_port, 4103);

  const auto status = Reply("GET", "/host/status", settings, {}, true);
  ASSERT_TRUE(status);
  const auto body = ReadObject(status->body);
  ASSERT_TRUE(body);
  const base::DictValue* gateway = body->FindDict("gateway");
  ASSERT_TRUE(gateway);
  EXPECT_EQ(gateway->FindInt("port").value_or(0), 3017);
  EXPECT_EQ(*gateway->FindString("bind_host"), "127.0.0.1");
  EXPECT_EQ(*gateway->FindString("runtime_url"), "http://127.0.0.1:3017");
  EXPECT_EQ(*gateway->FindString("local_url"), "http://127.0.0.1:3017");
  EXPECT_EQ(*gateway->FindString("ui_url"), "chrome-untrusted://magican-app");

  const auto configured_bind = settings::ReadRouteSettings(
      "[host_gateway]\nbind_host = \"127.0.0.2\"\nport = 0b1111_1010_0001\n");
  EXPECT_EQ(configured_bind.runtime_url, "http://127.0.0.2:4001");
}

TEST(HostRoutesTest, UnloadableSettingsUseDesktopDefaults) {
  for (const std::string_view document : {
           "=\n",
           "[network]\nmagician_port = 4102\nmagician_port = 4103\n",
           "network = { magician_port = 4001 }\n[network]\n",
           "[network]\nmagician_port = 4__102\n",
           "[network]\nmagician_port = 4102_\n",
           "[network]\nmagician_port = 08080\n",
           "[network]\nmagician_port = -1\n",
           "[network]\nmagician_port = 65536\n",
           "[network]\nengine_base_url = 123\n",
           "[network]\nengine_base_url = \"\\u0000\"\n",
           "[api_keys.openai]\nsecret = \"x\"\n",
           "general = { runtime_root = 'relative' }\n"
           "[network]\nmagician_port = 4102\n",
           "[network]\nmagician_port = 4102\n"
           "[general]\nruntime_root = false\n",
           "[network]\nmagician_port = 4102\n[general]\n"
           "runtime_root = 'relative'\n",
       }) {
    SCOPED_TRACE(document);
    const auto settings = settings::ReadRouteSettings(document);
    const auto reply =
        Reply("GET", "/host/runtime/endpoints", settings, {}, true);
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->status, 200);
    const auto body = ReadObject(reply->body);
    ASSERT_TRUE(body);
    EXPECT_EQ(*body->FindString("magicianHealthUrl"),
              "http://127.0.0.1:3002/health");
    const auto status = Reply("GET", "/host/status", settings, {}, true);
    ASSERT_TRUE(status);
    const auto status_body = ReadObject(status->body);
    ASSERT_TRUE(status_body);
    const auto* gateway = status_body->FindDict("gateway");
    ASSERT_TRUE(gateway);
    EXPECT_EQ(gateway->FindInt("port").value_or(0), 3017);
  }
  const auto unbound =
      settings::ReadRouteSettings("[network]\nmagician_port = -0\n");
  EXPECT_EQ(unbound.magician_port, 0);
  EXPECT_EQ(Reply("GET", "/host/runtime/endpoints", unbound, {}, true)->status,
            503);
  const auto oversized = settings::ReadRouteSettings(
      std::string(settings::kMaxSettingsDocumentBytes + 1, 'a'));
  EXPECT_EQ(oversized.magician_port, 3002);
  EXPECT_EQ(Reply("GET", "/health", std::nullopt, {}, true)->status, 200);
}

TEST(HostRoutesTest, RuntimeDiscoveryRequiresACleanEngineOrigin) {
  settings::RouteSettings settings;
  for (const std::string_view invalid : {
           "ws://127.0.0.1:3002",
           "ftp://127.0.0.1:3002",
           "https://",
           "http://notes.example",
           "http://127.0.0.2",
           "http://[::1]:4102",
           "http://127.0.0.1:0",
           "http://127.0.0.1:70000",
           "https://user:private@notes.example",
           "https://notes.example/path",
           "https://notes.example/?private",
           "https://notes.example/#private",
       }) {
    SCOPED_TRACE(invalid);
    settings.engine_base_url = invalid;
    const auto reply =
        Reply("GET", "/host/runtime/endpoints", settings, {}, true);
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->status, 503);
    const auto body = ReadObject(reply->body);
    ASSERT_TRUE(body);
    EXPECT_EQ(*body->FindString("error"), "runtime endpoints unavailable");
    EXPECT_FALSE(body->contains("magicianApiBase"));
    EXPECT_EQ(reply->body.find("private"), std::string::npos);
  }
  settings.engine_base_url = " https://notes.example/// ";
  const auto reply =
      Reply("GET", "/host/runtime/endpoints", settings, {}, true);
  ASSERT_TRUE(reply);
  EXPECT_EQ(reply->status, 200);
  const auto body = ReadObject(reply->body);
  ASSERT_TRUE(body);
  EXPECT_EQ(*body->FindString("magicianHealthUrl"),
            "https://notes.example/health");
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
  constexpr std::array kKeys = {"microphone",       "input_monitoring",
                                "accessibility",    "speech_recognition",
                                "full_disk_access", "automation_messages",
                                "screen_recording", "cua_driver"};
  constexpr std::array kStates = {"granted", "missing", "granted", "unknown",
                                  "unknown", "missing", "granted", "unknown"};
  static_assert(kKeys.size() == kStates.size());
  ASSERT_EQ(rows->size(), kKeys.size());
  for (size_t i = 0; i < kKeys.size(); ++i) {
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
           std::pair{"POST", "/host/presence/start"},
           std::pair{"POST", "/host/presence/stop"},
           std::pair{"POST", "/host/presence/restart"},
           std::pair{"GET", "/health/"},
           std::pair{"POST", "/host/app/open"},
       }) {
    EXPECT_FALSE(Reply(method, path, {}, {}, true).has_value());
  }
}

TEST(HostRoutesTest, LegacyPresenceGetRefusesMutation) {
  for (auto path : {"/host/presence/start", "/host/presence/stop",
                    "/host/presence/restart"}) {
    const auto reply = Reply("GET", path, {}, {}, true);
    ASSERT_TRUE(reply);
    EXPECT_EQ(405, reply->status);
    const auto body = ReadObject(reply->body);
    ASSERT_TRUE(body);
    EXPECT_EQ(*body->FindString("error"), "use POST for process mutations");
    EXPECT_TRUE(IsCheckedHostRoute("GET", path));
    EXPECT_FALSE(IsCheckedHostRoute("POST", path));
  }
}

TEST(HostRoutesTest, PendingApprovalsRoutesToTheShell) {
  const auto reply = ReplyForPendingApprovals(
      "POST", "/host/app/pending-approvals", R"({"count":3})",
      [](unsigned int count) {
        EXPECT_EQ(3u, count);
        return AppOpenResult::kPosted;
      });
  ASSERT_TRUE(reply);
  EXPECT_EQ(200, reply->status);
  EXPECT_TRUE(IsCheckedHostRoute("POST", "/host/app/pending-approvals"));
  EXPECT_FALSE(IsCheckedHostRoute("GET", "/host/app/pending-approvals"));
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

  const std::optional<RouteReply> missing =
      ReplyForAppOpen("POST", "/host/app/open", R"({})", &CaptureAppOpen);
  ASSERT_TRUE(missing);
  EXPECT_EQ(400, missing->status);
  EXPECT_EQ(guard.capture.calls, 0);

  const std::string huge =
      std::string(R"({"path":")") + std::string(2049, 'a') + "\"}";
  const std::optional<RouteReply> over =
      ReplyForAppOpen("POST", "/host/app/open", huge, &CaptureAppOpen);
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

  EXPECT_FALSE(ReplyForAppOpen("GET", "/host/app/open", R"({"path":"/home"})",
                               &CaptureAppOpen)
                   .has_value());
  EXPECT_TRUE(IsCheckedHostRoute("POST", "/host/app/open"));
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
