// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_enrollment.h"

#include "base/json/json_reader.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::edge {
namespace {

TEST(EdgeEnrollmentTest,
     AcceptsOnlyTheDesktopRouteWithOneTicketAndHttpsOrigin) {
  auto ticket = ParseEnrollmentLink(
      GURL("magican://connect?base=https%3A%2F%2Fengine.example&kind=desktop"
           "&id=single-id&secret=only-secret"));
  ASSERT_TRUE(ticket);
  EXPECT_EQ(GURL("https://engine.example/"), ticket->origin);
  EXPECT_EQ("single-id", ticket->id);
  EXPECT_EQ("only-secret", ticket->secret);
  EXPECT_TRUE(ParseEnrollmentLink(
      GURL("magican-desktop://connect/?base=https%3A%2F%2Fengine.example"
           "&kind=desktop&id=single-id&secret=only-secret")));
  for (const char* url : {
           "magican://connect?base=https://"
           "engine.example&kind=ios&id=a&secret=b",
           "magican://connect?base=http://"
           "engine.example&kind=desktop&id=a&secret=b",
           "magican://connect?base=https://"
           "localhost&kind=desktop&id=a&secret=b",
           "magican://connect?base=https://engine.example/"
           "path&kind=desktop&id=a&secret=b",
           "magican://connect?base=https://"
           "user@engine.example&kind=desktop&id=a&secret=b",
           "magican://connect?base=https://"
           "engine.example&kind=desktop&id=a&id=b&secret=c",
           "magican://connect?base=https://"
           "engine.example&kind=desktop&id=a&secret=%00",
           "magican://connect?base=https://"
           "engine.example&kind=desktop&id=a&secret=b#fragment",
           "magican://elsewhere?base=https://"
           "engine.example&kind=desktop&id=a&secret=b",
       }) {
    EXPECT_FALSE(ParseEnrollmentLink(GURL(url)));
  }
}

TEST(EdgeEnrollmentTest, DoesNotAcceptAnotherDeviceOrMobileCredential) {
  constexpr char response[] =
      R"({"device_id":"desktop-a","client_kind":"desktop","token":"fixture",)"
      R"("label":"Browser","workspace":"default","principal":"owner"})";
  auto profile = DecodeEnrolledProfile(GURL("https://engine.example/"),
                                       "desktop-a", response);
  ASSERT_TRUE(profile);
  const auto fields =
      base::JSONReader::ReadDict(*profile, base::JSON_PARSE_RFC);
  ASSERT_TRUE(fields);
  const auto* origin = fields->FindString("origin");
  ASSERT_TRUE(origin);
  EXPECT_EQ("https://engine.example", *origin);
  EXPECT_EQ(1, fields->FindInt("schema_version"));
  EXPECT_FALSE(DecodeEnrolledProfile(GURL("https://engine.example/"),
                                     "desktop-b", response));
  EXPECT_FALSE(DecodeEnrolledProfile(
      GURL("https://engine.example/"), "desktop-a",
      R"({"device_id":"desktop-a","client_kind":"ios","token":"fixture"})"));
}

TEST(EdgeEnrollmentTest, ImportsOnlyAnOriginBoundGatewayObject) {
  constexpr char response[] =
      R"({"device_id":"desktop-a","client_kind":"desktop","token":"fixture",)"
      R"("label":"Browser","workspace":"default","principal":"owner",)"
      R"("outer_gateway_headers":{"origin":"https://engine.example",)"
      R"("revision":"first","headers":[]}})";
  auto profile = DecodeEnrolledProfile(GURL("https://engine.example/"),
                                       "desktop-a", response);
  ASSERT_TRUE(profile);
  auto fields = base::JSONReader::ReadDict(*profile, base::JSON_PARSE_RFC);
  ASSERT_TRUE(fields);
  EXPECT_TRUE(fields->FindDict("outer_gateway_headers"));
  EXPECT_FALSE(DecodeEnrolledProfile(GURL("https://other.example/"),
                                     "desktop-a", response));
}

}  // namespace
}  // namespace magican::edge
