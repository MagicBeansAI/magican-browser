// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/android_observation_route.h"

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/values.h"
#include "chrome/browser/magican/host/forward_table.h"
#include "chrome/browser/magican/host/host_gateway_request.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::host {
namespace {

settings::RouteSettings Configured() {
  settings::RouteSettings settings;
  settings.magician_port = 4102;
  settings.ui_url = "http://localhost:4173";
  return settings;
}

std::string Head(std::string_view origin) {
  return base::StrCat(
      {"POST /host/ui/android-observation HTTP/1.1\r\nOrigin: ", origin});
}

// Desktop's own case list (host_gateway.rs:4520-4558).
TEST(AndroidObservationRouteTest, AcceptsPackagedAppAndEngineOrigins) {
  for (const char* origin : {"chrome-untrusted://magican-app", "http://127.0.0.1:4102",
                             "http://[::1]:4102"}) {
    EXPECT_EQ(origin, TrustedLocalSettingsOrigin(Head(origin), Configured()));
  }
  for (const char* origin :
       {"http://localhost:4173", "https://localhost:4173", "http://evil.example:4173",
        "chrome-untrusted://magican-app.evil",
        "http://localhost:4103", "http://localhost:9999",
        "http://localhost:4102/", "http://localhost:04102",
        "http://localhost:4173/path", "http://user@localhost:4173",
        "http://localhost:4173?x", "null", ""}) {
    EXPECT_FALSE(TrustedLocalSettingsOrigin(Head(origin), Configured()))
        << origin;
  }
  EXPECT_FALSE(TrustedLocalSettingsOrigin(
      "POST /host/ui/android-observation HTTP/1.1\r\nOrigin: "
      "http://localhost:4173\r\norigin: http://localhost:4173",
      Configured()));
  EXPECT_FALSE(TrustedLocalSettingsOrigin(
      "POST /host/ui/android-observation HTTP/1.1\r\nHost: x", Configured()));
}

struct OpenCapture {
  int calls = 0;
  std::string trust_mode;
  bool posted = true;
};

OpenCapture& Capture() {
  static base::NoDestructor<OpenCapture> capture;
  return *capture;
}

bool CaptureOpen(std::string_view trust_mode) {
  ++Capture().calls;
  Capture().trust_mode = std::string(trust_mode);
  return Capture().posted;
}

class AndroidObservationReplyTest : public testing::Test {
 protected:
  void SetUp() override {
    Capture() = {};
    SetAndroidObservationOpener(base::BindRepeating(&CaptureOpen));
  }
  void TearDown() override { SetAndroidObservationOpener({}); }

  std::optional<RouteReply> Post(std::string_view target,
                                 std::string_view origin,
                                 std::string_view body = {}) {
    std::string frame = base::StrCat(
        {"POST ", target, " HTTP/1.1\r\nOrigin: ", origin, "\r\n"});
    if (!body.empty()) {
      base::StrAppend(
          &frame, {"Content-Length: ", std::to_string(body.size()), "\r\n"});
    }
    base::StrAppend(&frame, {"\r\n", body});
    const auto head = ParseGatewayRequestHead(frame);
    EXPECT_TRUE(head.has_value());
    if (!head.has_value()) {
      return std::nullopt;
    }
    return ReplyForAndroidObservation(head->method, head->path, frame,
                                      Configured());
  }
};

TEST_F(AndroidObservationReplyTest, OpensTheReviewedTrustMode) {
  for (const char* mode : {kPlayIntegrityTrust, kOwnerPinnedTrust}) {
    const auto reply =
        Post(base::StrCat({"/host/ui/android-observation?trust=", mode}),
             "chrome-untrusted://magican-app");
    ASSERT_TRUE(reply);
    EXPECT_EQ(200, reply->status);
    EXPECT_EQ("chrome-untrusted://magican-app", reply->allow_origin);
    const auto body =
        base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
    ASSERT_TRUE(body);
    EXPECT_EQ(true, body->FindBool("opened"));
    EXPECT_EQ(mode, Capture().trust_mode);
  }
  EXPECT_EQ(2, Capture().calls);
}

TEST_F(AndroidObservationReplyTest, RefusesOtherOriginsWithoutCors) {
  const auto reply = Post("/host/ui/android-observation?trust=play_integrity",
                          "http://evil.example:4173");
  ASSERT_TRUE(reply);
  EXPECT_EQ(403, reply->status);
  EXPECT_FALSE(reply->allow_origin);
  EXPECT_EQ(0, Capture().calls);
}

TEST_F(AndroidObservationReplyTest, RefusesUnreviewedModesAndBodies) {
  for (const char* target :
       {"/host/ui/android-observation", "/host/ui/android-observation?trust=",
        "/host/ui/android-observation?trust=sideload",
        "/host/ui/android-observation?trust=play_integrity&x=1",
        "/host/ui/android-observation?x=1&trust=play_integrity"}) {
    const auto reply = Post(target, "http://127.0.0.1:4102");
    ASSERT_TRUE(reply) << target;
    EXPECT_EQ(400, reply->status) << target;
    EXPECT_EQ("http://127.0.0.1:4102", reply->allow_origin);
    const auto body =
        base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
    ASSERT_TRUE(body);
    EXPECT_EQ(false, body->FindBool("opened"));
  }
  const auto with_body =
      Post("/host/ui/android-observation?trust=play_integrity",
           "http://127.0.0.1:4102", "{}");
  ASSERT_TRUE(with_body);
  EXPECT_EQ(400, with_body->status);
  EXPECT_EQ(0, Capture().calls);
}

TEST_F(AndroidObservationReplyTest, NoWindowIsUnavailable) {
  Capture().posted = false;
  auto reply = Post("/host/ui/android-observation?trust=play_integrity",
                    "chrome-untrusted://magican-app");
  ASSERT_TRUE(reply);
  EXPECT_EQ(503, reply->status);
  SetAndroidObservationOpener({});
  reply = Post("/host/ui/android-observation?trust=play_integrity",
               "chrome-untrusted://magican-app");
  ASSERT_TRUE(reply);
  EXPECT_EQ(503, reply->status);
}

TEST(AndroidObservationRouteTest, OnlyTheApprovalPostIsChecked) {
  EXPECT_FALSE(ReplyForAndroidObservation("GET", "/host/ui/android-observation",
                                          "", Configured()));
  EXPECT_FALSE(
      ReplyForAndroidObservation("POST", "/host/ui/android", "", Configured()));
  EXPECT_TRUE(IsCheckedHostRoute("POST", "/host/ui/android-observation"));
  EXPECT_FALSE(IsCheckedHostRoute("GET", "/host/ui/android-observation"));
  EXPECT_FALSE(IsCheckedHostRoute("POST", "/host/ui/android"));
}

}  // namespace
}  // namespace magican::host
