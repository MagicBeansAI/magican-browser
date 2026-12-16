// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_policy.h"

#include <stdint.h>

#include <array>
#include <string>

#include "base/files/file_path.h"
#include "base/json/json_writer.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::credential {
namespace {

std::string Stored(std::string_view origin, std::string_view token, bool null_token) {
  base::DictValue dict;
  dict.Set("version", 1);
  dict.Set("origin", origin);
  if (null_token) {
    dict.Set("token", base::Value());
  } else {
    dict.Set("token", token);
  }
  return *base::WriteJson(dict);
}

ApiOrigin HttpsExample() {
  return ApiOrigin{"https", "notes.example", 443};
}

TEST(MagicanCredentialPolicy, WorkspaceAccountsSeparateOwnerAndWorkspace) {
  const auto origin = HttpsExample();
  const auto first = EdgeWorkspaceKeychainAccount(origin, "ada", "work");
  ASSERT_FALSE(first.empty());
  EXPECT_NE(first, EdgeKeychainAccount(origin));
  EXPECT_NE(first, EdgeWorkspaceKeychainAccount(origin, "ada", "personal"));
  EXPECT_NE(first, EdgeWorkspaceKeychainAccount(origin, "other", "work"));
  EXPECT_NE(EdgeWorkspaceKeychainAccount(origin, "a", "bc"),
            EdgeWorkspaceKeychainAccount(origin, "ab", "c"));
  EXPECT_TRUE(EdgeWorkspaceKeychainAccount(origin, "", "work").empty());
  EXPECT_TRUE(EdgeWorkspaceKeychainAccount(origin, "ada", "work\n").empty());
}

TEST(MagicanCredentialPolicy, StoredSecretLimitIsTheAllowlist) {
  EXPECT_EQ(StoredSecretLimit(kEngineSessionService), kMaxStoredSecretBytes);
  EXPECT_EQ(StoredSecretLimit(kSetupAdminService), kMaxStoredSecretBytes);
  EXPECT_EQ(StoredSecretLimit(kFeedFirstSessionService), kMaxStoredSecretBytes);
  EXPECT_EQ(StoredSecretLimit(kFeedFirstCipherService), kMaxStoredSecretBytes);
  EXPECT_EQ(StoredSecretLimit(kEdgeService), kMaxStoredSecretBytes);
  EXPECT_EQ(StoredSecretLimit(kEdgeGatewayService),
            kMaxEdgeGatewayEncodedBytes);
  EXPECT_EQ(StoredSecretLimit(kMacosIdentityService), kMaxStoredSecretBytes);
  EXPECT_EQ(StoredSecretLimit(kAndroidOwnerService), kMaxStoredSecretBytes);
  EXPECT_EQ(StoredSecretLimit("ai.magicbeans.other"), std::nullopt);
  EXPECT_EQ(StoredSecretLimit(""), std::nullopt);
}

TEST(MagicanCredentialPolicy, NamesTheKeychainServices) {
  EXPECT_TRUE(IsNamedKeychainService(kEngineSessionService));
  EXPECT_TRUE(IsNamedKeychainService(kSetupAdminService));
  EXPECT_TRUE(IsNamedKeychainService(kFeedFirstSessionService));
  EXPECT_TRUE(IsNamedKeychainService(kFeedFirstCipherService));
  EXPECT_TRUE(IsNamedKeychainService(kEdgeService));
  EXPECT_TRUE(IsNamedKeychainService(kMacosIdentityService));
  EXPECT_TRUE(IsNamedKeychainService(kAndroidOwnerService));
  EXPECT_EQ(std::string(kFeedFirstSessionService),
            "ai.magicbeans.magican.browser.feed-first-session.v1");
  EXPECT_EQ(std::string(kFeedFirstCipherService),
            "ai.magicbeans.magican.feed-first-cipher.v1");
  EXPECT_EQ(std::string(kEngineSessionService),
            "ai.magicbeans.magican.desktop.engine-session.v1");
  EXPECT_EQ(std::string(kSetupAdminService),
            "ai.magicbeans.magican.desktop.setup-admin.v1");
  EXPECT_EQ(std::string(kEdgeService), "ai.magicbeans.magican.desktop.edge");
  EXPECT_EQ(std::string(kMacosIdentityService),
            "com.magicbeans.magician.app-macos-desktop-identity");
  EXPECT_EQ(std::string(kAndroidOwnerService),
            "com.magicbeans.magician.app-android-owner-anchor");
  EXPECT_FALSE(IsNamedKeychainService("com.magician.app-data"));
  EXPECT_FALSE(IsNamedKeychainService(""));
}

TEST(MagicanCredentialPolicy, AccountIsSixtyFourLowerHex) {
  EXPECT_TRUE(IsKeychainAccount(std::string(64, 'a')));
  EXPECT_FALSE(IsKeychainAccount(std::string(64, 'A')));
  EXPECT_FALSE(IsKeychainAccount(std::string(63, 'a')));
  EXPECT_FALSE(IsKeychainAccount(std::string(64, 'g')));
}

TEST(MagicanCredentialPolicy, Ipv6LoopbackHostHasNoBrackets) {
  const std::optional<ApiOrigin> origin = ParseApiOrigin("http://[::1]:80");
  ASSERT_TRUE(origin);
  EXPECT_EQ(origin->scheme, "http");
  EXPECT_EQ(origin->host, "::1");
  EXPECT_EQ(origin->port, 80);
  EXPECT_EQ(CanonicalEngineOrigin(*origin), "http://[::1]:80");
  EXPECT_EQ(EngineKeychainAccount(*origin),
            "b5ec2dbba12c5a47164b7546223aa832c264792bf7b03ebd8b2da25c1bab62f0");
}

TEST(MagicanCredentialPolicy, Blake3MatchesTheEmptyAndEngineAccounts) {
  EXPECT_EQ(Blake3Hex(""),
            "af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262");
  EXPECT_EQ(Blake3Hex(std::string_view("\0", 1)),
            "2d3adedff11b61f14c886e35afa036736dcd87a74d27b5c1510225d0f592e213");
  EXPECT_TRUE(Blake3Hex(std::string(1025, 'a')).empty());
  const ApiOrigin origin = HttpsExample();
  EXPECT_EQ(CanonicalEngineOrigin(origin), "https://notes.example:443");
  EXPECT_EQ(EngineKeychainAccount(origin),
            "8f016cdaec80bcbf6973a9d15cf7e77d51c24ab327dcd2a8c778bda89d1b0060");
  EXPECT_EQ(CanonicalEdgeOrigin(origin), "https://notes.example");
  EXPECT_EQ(EdgeKeychainAccount(origin),
            "origin:"
            "bd027d0b66663412fbc8767b5ffac2d440c6df3651bd8147ebce004ffc868dfa");
  const std::optional<ApiOrigin> omitted =
      ParseApiOrigin("https://notes.example");
  ASSERT_TRUE(omitted);
  EXPECT_EQ(EngineKeychainAccount(*omitted), EngineKeychainAccount(origin));
  EXPECT_EQ(SetupKeychainAccount(origin),
            "bd027d0b66663412fbc8767b5ffac2d440c6df3651bd8147ebce004ffc868dfa");
  EXPECT_NE(SetupKeychainAccount(origin), EngineKeychainAccount(origin));
}

TEST(MagicanCredentialPolicy, Blake3MatchesAcrossBlocks) {
  std::string input;
  for (size_t i = 0; i < 1024; ++i) {
    input.push_back(static_cast<char>(i % 251));
  }
  const std::string_view bytes(input);
  EXPECT_EQ(Blake3Hex(bytes.substr(0, 65)),
            "de1e5fa0be70df6d2be8fffd0e99ceaa8eb6e8c93a63f2d8d1c30ecb6b263dee");
  EXPECT_EQ(Blake3Hex(bytes),
            "42214739f095a406f3fc83deb889744ac00df831c10daa55189b5d121c855af7");
}

TEST(MagicanCredentialPolicy, SetupAccountUsesTheWhatwgOrigin) {
  const std::optional<ApiOrigin> loopback = ParseApiOrigin("http://[::1]:80");
  ASSERT_TRUE(loopback);
  EXPECT_EQ(CanonicalEdgeOrigin(*loopback), "http://[::1]");
  EXPECT_EQ(SetupKeychainAccount(*loopback),
            "98667c156cbca899e96f3f25e91a6bb5d074ccd073ade638ddc2bccc0c2d3088");
  EXPECT_NE(SetupKeychainAccount(*loopback), EngineKeychainAccount(*loopback));
  const std::optional<ApiOrigin> local = ParseApiOrigin("http://localhost");
  ASSERT_TRUE(local);
  EXPECT_EQ(CanonicalEdgeOrigin(*local), "http://localhost");
  EXPECT_EQ(SetupKeychainAccount(*local),
            "164478359938ee04024eda043bebd4108998c01425410002eea8ba8b5517adbb");
  const ApiOrigin custom{"https", "notes.example", 8443};
  EXPECT_EQ(CanonicalEdgeOrigin(custom), CanonicalEngineOrigin(custom));
  EXPECT_EQ(SetupKeychainAccount(custom), EngineKeychainAccount(custom));
}

TEST(MagicanCredentialPolicy, Blake3MatchesAcrossBlocksAndTreeBoundaries) {
  std::string input;
  for (size_t i = 0; i < 3073; ++i) {
    input.push_back(static_cast<char>(i % 251));
  }
  const std::string_view bytes(input);
  EXPECT_EQ(Blake3Hex(bytes.substr(0, 65)),
            "de1e5fa0be70df6d2be8fffd0e99ceaa8eb6e8c93a63f2d8d1c30ecb6b263dee");
  EXPECT_EQ(Blake3Hex(bytes.substr(0, 1024)),
            "42214739f095a406f3fc83deb889744ac00df831c10daa55189b5d121c855af7");
  EXPECT_EQ(Blake3DocumentHex(bytes.substr(0, 1025)),
            "d00278ae47eb27b34faecf67b4fe263f82d5412916c1ffd97c8cb7fb814b8444");
  EXPECT_EQ(Blake3DocumentHex(bytes.substr(0, 2048)),
            "e776b6028c7cd22a4d0ba182a8bf62205d2ef576467e838ed6f2529b85fba24a");
  EXPECT_EQ(Blake3DocumentHex(bytes),
            "7124b49501012f81cc7f11ca069ec9226cecb8a2c850cfe644e327d22d3e1cd3");
  Blake3Hasher streaming;
  streaming.Update(base::as_byte_span(bytes.substr(0, 1024)));
  streaming.Update(base::as_byte_span(bytes.substr(1024, 7)));
  streaming.Update(base::as_byte_span(bytes.substr(1031)));
  EXPECT_EQ(streaming.FinalHex(), Blake3DocumentHex(bytes));
}

TEST(MagicanCredentialPolicy, KeyedBlake3MatchesAcrossChunkBoundaries) {
  std::array<uint8_t, 32> key{};
  for (size_t index = 0; index < key.size(); ++index) {
    key[index] = static_cast<uint8_t>(index);
  }
  std::string input;
  for (size_t index = 0; index < 3073; ++index) {
    input.push_back(static_cast<char>(index % 251));
  }
  Blake3Hasher mac(key);
  const auto bytes = base::as_byte_span(input);
  mac.Update(bytes.first<1024>());
  mac.Update(bytes.subspan<1024>());
  EXPECT_EQ(mac.FinalHex(),
            "66eabf3a0a1a262221ee9eed633621a5065e4e73d098277c7de4162559edb9b4");
}

TEST(MagicanCredentialPolicy, HttpIsLoopbackOnly) {
  EXPECT_TRUE(ParseApiOrigin("http://127.0.0.1:9"));
  EXPECT_TRUE(ParseApiOrigin("http://localhost"));
  EXPECT_TRUE(ParseApiOrigin("http://[::1]:80"));
  EXPECT_FALSE(ParseApiOrigin("http://notes.example"));
  EXPECT_FALSE(ParseApiOrigin("http://user@127.0.0.1"));
  EXPECT_FALSE(ParseApiOrigin("file:///api/magician/"));
  const std::optional<ApiOrigin> https = ParseApiOrigin("https://notes.example");
  ASSERT_TRUE(https);
  EXPECT_EQ(https->scheme, "https");
  EXPECT_EQ(https->host, "notes.example");
  EXPECT_EQ(https->port, 443);
  const std::optional<ApiOrigin> with_port =
      ParseApiOrigin("https://notes.example:443");
  ASSERT_TRUE(with_port);
  EXPECT_EQ(*https, *with_port);
  const std::optional<ApiOrigin> wss = ParseApiOrigin("wss://notes.example/ignored");
  ASSERT_TRUE(wss);
  EXPECT_EQ(*wss, *https);
}

TEST(MagicanCredentialPolicy, TrustedUrlMatchesTheSelectedOrigin) {
  const ApiOrigin origin = HttpsExample();
  EXPECT_TRUE(IsTrustedApiUrl("https://notes.example/api/magician/v2/health", origin));
  EXPECT_TRUE(IsTrustedApiUrl("wss://notes.example/api/magician/v2/stream", origin));
  EXPECT_FALSE(IsTrustedApiUrl("https://notes.example/api/other", origin));
  EXPECT_FALSE(IsTrustedApiUrl("https://notes.example/api/magician", origin));
  EXPECT_FALSE(IsTrustedApiUrl("https://other.example/api/magician/v2/health", origin));
  EXPECT_FALSE(IsTrustedApiUrl("https://user:pw@notes.example/api/magician/v2/health", origin));
  EXPECT_FALSE(IsTrustedApiUrl("http://notes.example/api/magician/v2/health", origin));
}

TEST(MagicanCredentialPolicy, MethodsAndCallerHeaders) {
  EXPECT_TRUE(IsAllowedMethod("GET"));
  EXPECT_TRUE(IsAllowedMethod("DELETE"));
  EXPECT_FALSE(IsAllowedMethod("get"));
  EXPECT_FALSE(IsAllowedMethod("OPTIONS"));
  EXPECT_TRUE(IsAllowedCallerHeader("accept"));
  EXPECT_TRUE(IsAllowedCallerHeader("content-type"));
  EXPECT_FALSE(IsAllowedCallerHeader("authorization"));
  EXPECT_FALSE(IsAllowedCallerHeader(kSetupTokenHeader));
}

TEST(MagicanCredentialPolicy, SessionDecodeChecksOriginAndDropsEmptyToken) {
  const ApiOrigin origin = HttpsExample();
  auto token = DecodeEngineSession(origin, Stored("https://notes.example", "sekret", false));
  ASSERT_TRUE(token.has_value()) << token.error();
  ASSERT_TRUE(token->has_value());
  EXPECT_EQ(**token, "sekret");

  auto logout = DecodeEngineSession(origin, Stored("https://notes.example:443", "", true));
  ASSERT_TRUE(logout.has_value()) << logout.error();
  EXPECT_FALSE(logout->has_value());

  auto other = DecodeEngineSession(origin, Stored("https://other.example", "sekret", false));
  EXPECT_FALSE(other.has_value());

  auto extra = DecodeEngineSession(
      origin, R"({"version":1,"origin":"https://notes.example","token":"sekret","extra":1})");
  EXPECT_FALSE(extra.has_value());

  auto spaced = DecodeEngineSession(
      origin, R"({"version":1,"origin":"https://notes.example","token":"bad token"})");
  EXPECT_FALSE(spaced.has_value());
}

TEST(MagicanCredentialPolicy, SetupTokenRejectsEmptyAndOtherOrigin) {
  const ApiOrigin origin = HttpsExample();
  auto token = DecodeSetupToken(
      origin, R"({"version":1,"origin":"https://notes.example","token":"setup-token"})");
  ASSERT_TRUE(token.has_value()) << token.error();
  EXPECT_EQ(*token, "setup-token");

  auto empty = DecodeSetupToken(
      origin, R"({"version":1,"origin":"https://notes.example","token":"  "})");
  EXPECT_FALSE(empty.has_value());

  auto other = DecodeSetupToken(
      origin, R"({"version":1,"origin":"https://other.example","token":"setup-token"})");
  EXPECT_FALSE(other.has_value());
}

TEST(MagicanCredentialPolicy, FrameRejectsTrailingAndOversize) {
  const std::string payload = "{}";
  std::string bytes(sizeof(uint32_t), '\0');
  bytes[0] = 2;
  bytes.append(payload);
  const CredentialFrame ok = ParseCredentialFrame(bytes);
  EXPECT_EQ(ok.status, FrameStatus::kOk);
  EXPECT_EQ(ok.payload, payload);

  bytes.push_back('x');
  EXPECT_EQ(ParseCredentialFrame(bytes).status, FrameStatus::kTrailing);

  std::string huge(sizeof(uint32_t), '\0');
  const uint32_t length = static_cast<uint32_t>(kMaxRequestFrameBytes) + 1;
  huge[0] = static_cast<char>(length & 0xff);
  huge[1] = static_cast<char>((length >> 8) & 0xff);
  huge[2] = static_cast<char>((length >> 16) & 0xff);
  huge[3] = static_cast<char>((length >> 24) & 0xff);
  EXPECT_EQ(ParseCredentialFrame(huge).status, FrameStatus::kTooLarge);
  EXPECT_EQ(ParseCredentialFrame("").status, FrameStatus::kMalformed);
}

}  // namespace
}  // namespace magican::credential
