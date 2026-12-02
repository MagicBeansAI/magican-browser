// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/desktop_identity.h"

#include <string>

#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

// RFC 8032 test vector encoded with Ring's PKCS#8 v2 envelope.
constexpr std::string_view kFixture =
    "MFECAQEwBQYDK2VwBCIEIJ1hsZ3v/VpguoRK9JLsLMREScVpezJpGXA7rAMcrn9ggSEA"
    "11qYAYKxCrfVS/7TyWQHOg7hcvPapiMlrwIaaPcHURo=";

TEST(DesktopIdentityTest, ImportsRingKeyAndChecksEmbeddedPublicKey) {
  auto key = DecodeLegacyDesktopIdentity(kFixture);
  ASSERT_TRUE(key);
  const auto public_key = key->ToEd25519PublicKey();
  EXPECT_EQ("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
            base::HexEncodeLower(public_key));

  std::string wrong_public(kFixture);
  wrong_public[70] = 'X';
  EXPECT_FALSE(DecodeLegacyDesktopIdentity(wrong_public));
  EXPECT_FALSE(DecodeLegacyDesktopIdentity(kFixture.substr(1)));
}

TEST(DesktopIdentityTest, AttestationBindsTheFreshApprovalAndChallenge) {
  const DesktopIdentityMetadata identity{
      "desktop-identity:test",
      "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", ""};
  const std::string code_digest =
      base::StrCat({"blake3:", std::string(64, 'a')});
  const std::string host_digest =
      base::StrCat({"blake3:", std::string(64, 'b')});
  const DesktopIdentityApproval approval{code_digest, 1300};
  base::DictValue challenge;
  challenge.Set("schema", "magician.app-macos-desktop-identity.v1");
  challenge.Set("desktop_identity_key_id", identity.key_id);
  challenge.Set("desktop_identity_public_key_hex", identity.public_key_hex);
  challenge.Set("challenge_nonce", "nonce:fixture");
  challenge.Set("owner_approval_code_digest", code_digest);
  challenge.Set("issued_at_ms", 1000);
  challenge.Set("expires_at_ms", 2000);
  const auto request = base::WriteJson(challenge);
  ASSERT_TRUE(request);
  const auto attestation = internal::PrepareDesktopIdentityAttestation(
      *request, approval, host_digest, identity, 1200);
  ASSERT_TRUE(attestation);
  EXPECT_EQ(credential::Blake3DocumentHex(attestation->challenge_json),
            "1960a1e76eab2dcb0511ac6228221bdc91caa6d33dce1c021c530714946224ae");
  EXPECT_EQ(credential::Blake3DocumentHex(attestation->signing_bytes),
            "ff2af306a5b725d6415f9da67a31cd0ddac3961b9b7a254fc490baa70530881b");
  EXPECT_FALSE(internal::PrepareDesktopIdentityAttestation(
      *request, approval, host_digest, identity, 1300));
  EXPECT_FALSE(internal::PrepareDesktopIdentityAttestation(
      *request, approval, host_digest, identity, 999));
  EXPECT_FALSE(internal::PrepareDesktopIdentityAttestation(
      *request, DesktopIdentityApproval{host_digest, 1300}, host_digest,
      identity, 1200));
  auto other_identity = identity;
  other_identity.key_id = "desktop-identity:other";
  EXPECT_FALSE(internal::PrepareDesktopIdentityAttestation(
      *request, approval, host_digest, other_identity, 1200));
}

}  // namespace
}  // namespace magican::apps_owner
