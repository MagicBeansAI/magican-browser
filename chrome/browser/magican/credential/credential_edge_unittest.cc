// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_edge.h"

#include <string>

#include "base/strings/string_util.h"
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

TEST(MagicanCredentialEdge, WorkspaceScopeRequiresTheAuthenticatedOrigin) {
  const auto scope = EdgeProfileScope(Notes(), kProfile);
  ASSERT_TRUE(scope);
  EXPECT_EQ(scope->first, "user@example.com");
  EXPECT_EQ(scope->second, "notes");
  EXPECT_FALSE(EdgeProfileScope(GURL("https://other.example/"), kProfile));
  EXPECT_FALSE(EdgeProfileScope(Notes(), "{bad json}"));
}

TEST(MagicanCredentialEdge, OuterHeadersIsBoundToTheExactHttpsOrigin) {
  auto headers = DecodeEdgeOuterHeaders(Notes(), kProfile);
  ASSERT_TRUE(headers);
  const EdgeOuterHeaders expected = {{"cf-access-client-id", "cf-id"},
                                     {"cf-access-client-secret", "cf-secret"}};
  EXPECT_EQ(*headers, expected);
  EXPECT_FALSE(
      DecodeEdgeOuterHeaders(GURL("https://notes.example:8443/"), kProfile));
  EXPECT_FALSE(
      DecodeEdgeOuterHeaders(GURL("https://other.example/"), kProfile));
  EXPECT_FALSE(DecodeEdgeOuterHeaders(GURL("http://notes.example/"), kProfile));
}

TEST(MagicanCredentialEdge, AbsentOuterHeadersIsValidForAnEnrolledOrigin) {
  auto headers = DecodeEdgeOuterHeaders(
      Notes(),
      R"({"schema_version":1,"origin":"https://notes.example",)"
      R"("device_id":"device-1","label":"Desk","principal":"user@example.com",)"
      R"("workspace":"notes","token":"edge-token","cloudflare_access":null})");
  ASSERT_TRUE(headers);
  EXPECT_TRUE(headers->empty());
}

TEST(MagicanCredentialEdge, NativeProfileSharesExactOuterOriginCheck) {
  const auto native = DecodeEdgeProfileForTransport(Notes(), kProfile);
  ASSERT_TRUE(native);
  EXPECT_EQ(native->device_id, "device-1");
  EXPECT_EQ(native->workspace, "notes");
  EXPECT_EQ(native->principal, "user@example.com");
  EXPECT_EQ(native->outer_headers, *DecodeEdgeOuterHeaders(Notes(), kProfile));
  EXPECT_FALSE(DecodeEdgeProfileForTransport(
      GURL("https://notes.example/settings"), kProfile));
  EXPECT_FALSE(
      DecodeEdgeProfileForTransport(GURL("http://127.0.0.1:8080/"), kProfile));
}

TEST(MagicanCredentialEdge, GatewayHeadersCannotReplaceProtocolFields) {
  EXPECT_TRUE(ValidEdgeOuterHeaders({{"X-Company-Gateway", "ticket"}}));
  for (const char* name :
       {"Authorization", "Cookie", "Host", "Content-Length",
        "X-Magician-Device-Id", "X-Forwarded-Host", "Sec-WebSocket-Protocol",
        "X-Principal", "CF-Access-Jwt-Assertion", "X-Magdroid-Device"}) {
    EXPECT_FALSE(ValidEdgeOuterHeaders({{name, "value"}})) << name;
  }
  EXPECT_FALSE(ValidEdgeOuterHeaders(
      {{"X-Gateway-Token", "one"}, {"x-gateway-token", "two"}}));
  EXPECT_FALSE(ValidEdgeOuterHeaders({{"X Gateway", "value"}}));
  EXPECT_FALSE(ValidEdgeOuterHeaders({{"X-Gateway", "one\r\ntwo"}}));
  EXPECT_FALSE(
      ValidEdgeOuterHeaders(EdgeOuterHeaders(9, {"X-Gateway", "one"})));
}

TEST(MagicanCredentialEdge, GenericGatewayRollsBackToTheExistingLegacySchema) {
  constexpr std::string_view kGateway =
      R"({"origin":"https://notes.example","revision":"r1",)"
      R"("headers":[{"name":"Example-Token","value":"fixture-value"}]})";
  auto runtime = ComposeEdgeProfileForTransport(Notes(), kProfile, kGateway);
  ASSERT_TRUE(runtime);
  const EdgeOuterHeaders expected{{"Example-Token", "fixture-value"}};
  EXPECT_EQ(DecodeEdgeOuterHeaders(Notes(), *runtime), expected);
  EXPECT_FALSE(
      DecodeEdgeOuterHeaders(GURL("https://notes.example:444/"), *runtime));
  EXPECT_FALSE(DecodeEdgeOuterHeaders(GURL("http://127.0.0.1:444/"), *runtime));

  auto storage = SplitEdgeProfileForStorage(Notes(), *runtime);
  ASSERT_TRUE(storage);
  ASSERT_TRUE(storage->gateway_json);
  EXPECT_TRUE(AcceptedEdgeProfile(Notes(), storage->legacy_json));
  EXPECT_EQ(storage->legacy_json.find("fixture-value"), std::string::npos);
  auto legacy = SplitEdgeProfileForStorage(Notes(), kProfile);
  ASSERT_TRUE(legacy);
  EXPECT_FALSE(legacy->gateway_json);
  EXPECT_EQ(storage->gateway_account, legacy->gateway_account);

  std::string rotated_profile = kProfile;
  base::ReplaceSubstringsAfterOffset(&rotated_profile, 0, "edge-token",
                                     "rotated-token");
  auto rotated = SplitEdgeProfileForStorage(Notes(), rotated_profile);
  ASSERT_TRUE(rotated);
  EXPECT_NE(rotated->gateway_account, storage->gateway_account);
}

TEST(MagicanCredentialEdge, ExplicitEmptyGatewayClearsLegacyHeaders) {
  auto runtime = ComposeEdgeProfileForTransport(
      Notes(), kProfile,
      R"({"origin":"https://notes.example","revision":"r2","headers":[]})");
  ASSERT_TRUE(runtime);
  auto headers = DecodeEdgeOuterHeaders(Notes(), *runtime);
  ASSERT_TRUE(headers);
  EXPECT_TRUE(headers->empty());
  EXPECT_FALSE(ComposeEdgeProfileForTransport(
      Notes(), kProfile,
      R"({"origin":"https://other.example","revision":"r2","headers":[]})"));
  EXPECT_FALSE(ComposeEdgeProfileForTransport(Notes(), kProfile, "{}"));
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
