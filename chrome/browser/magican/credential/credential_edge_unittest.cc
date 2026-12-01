// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_edge.h"

#include <string>

#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::credential {
namespace {

constexpr char kProfile[] =
    R"({"cloudflare_access":{"client_id":"cf-id","client_secret":"cf-secret"},)"
    R"("device_id":"device-1","label":"Desk","origin":"https://notes.example",)"
    R"("principal":"user@example.com","schema_version":1,"token":"edge-token",)"
    R"("workspace":"notes"})";

GURL Notes() {
  return GURL("https://notes.example/");
}

TEST(MagicanCredentialEdge, AcceptsASchemaOneProfileForTheOrigin) {
  const std::optional<std::string> accepted =
      AcceptedEdgeProfile(Notes(), kProfile);
  ASSERT_TRUE(accepted);
  EXPECT_EQ(*accepted, kProfile);
  EXPECT_EQ(EdgeProfileDeviceId(Notes(), kProfile), "device-1");
}

TEST(MagicanCredentialEdge, OuterAccessIsBoundToTheExactHttpsOrigin) {
  auto access = DecodeEdgeOuterAccess(Notes(), kProfile);
  ASSERT_TRUE(access);
  EXPECT_EQ(access->client_id, "cf-id");
  EXPECT_EQ(access->client_secret, "cf-secret");
  EXPECT_FALSE(
      DecodeEdgeOuterAccess(GURL("https://notes.example:8443/"), kProfile));
  EXPECT_FALSE(DecodeEdgeOuterAccess(GURL("https://other.example/"), kProfile));
  EXPECT_FALSE(DecodeEdgeOuterAccess(GURL("http://notes.example/"), kProfile));
}

TEST(MagicanCredentialEdge, AbsentOuterAccessIsValidForAnEnrolledOrigin) {
  auto access = DecodeEdgeOuterAccess(
      Notes(),
      R"({"schema_version":1,"origin":"https://notes.example",)"
      R"("device_id":"device-1","label":"Desk","principal":"user@example.com",)"
      R"("workspace":"notes","token":"edge-token","cloudflare_access":null})");
  ASSERT_TRUE(access);
  EXPECT_TRUE(access->client_id.empty());
  EXPECT_TRUE(access->client_secret.empty());
}

TEST(MagicanCredentialEdge, RejectsACorruptOrForeignProfile) {
  EXPECT_FALSE(AcceptedEdgeProfile(GURL("https://other.example/"), kProfile));
  EXPECT_FALSE(AcceptedEdgeProfile(Notes(), R"({"schema_version":2})"));
  EXPECT_FALSE(AcceptedEdgeProfile(
      Notes(),
      R"({"schema_version":1,"origin":"https://notes.example",)"
      R"("device_id":"device-1","label":"Desk",)"
      R"("principal":"user@example.com","workspace":"notes",)"
      R"("token":"edge-token","extra":1})"));
  EXPECT_FALSE(AcceptedEdgeProfile(
      Notes(),
      R"({"schema_version":1,"origin":"https://notes.example",)"
      R"("device_id":"bad\ntoken","label":"Desk",)"
      R"("principal":"user@example.com","workspace":"notes",)"
      R"("token":"edge-token"})"));
  EXPECT_FALSE(EdgeProfileDeviceId(Notes(), "not-json"));
  EXPECT_FALSE(AcceptedEdgeProfile(Notes(), std::string(32 * 1024 + 1, '{')));
}

}  // namespace
}  // namespace magican::credential
