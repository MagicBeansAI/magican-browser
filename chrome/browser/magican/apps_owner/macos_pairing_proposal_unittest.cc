// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_pairing_proposal.h"

#include <array>
#include <limits>
#include <string>
#include <utility>

#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

TEST(MacosPairingProposalTest, VerifiesLegacyFullWidthRotation) {
  constexpr uint64_t kGeneration = std::numeric_limits<uint64_t>::max();
  std::array<uint8_t, 32> previous_key{};
  ASSERT_TRUE(base::HexStringToSpan(
      "1f1e1d1c1b1a191817161514131211100f0e0d0c0b0a09080706050403020100",
      previous_key));
  const MacosPairingPredecessor predecessor{kGeneration - 1, previous_key};
  const std::string attestation =
      base::StrCat({"blake3:", std::string(64, 'b')});
  const std::string endpoint = base::StrCat({"blake3:", std::string(64, 'a')});
  const std::string body = base::StrCat(
      {R"({"schema":"magician.app-macos-host-pairing.v1","setup_id":"setup:golden",)",
       R"("generation":18446744073709551615,"previous_generation":18446744073709551614,)",
       R"("key_id":"key:next","signing_key_hex":")",
       "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f",
       R"(","scope_binding_ref":"scope:pair",)",
       R"("gateway_action_url":"http://127.0.0.1:3017/host/apps/macos/action",)",
       R"("gateway_endpoint_digest":")", endpoint,
       R"(","desktop_identity_attestation_digest":")", attestation,
       R"(","requested_targets":[{"bundle_id":"com.example.reader","target_ref":"app:fixture"}],)",
       R"("issued_at_ms":1000,"expires_at_ms":2000,"signature":")",
       "14955a0e5749b4b1797d727dfc4b866aca1ac1f474af99cd3027c24102770cf6",
       R"(","rotation_signature":")",
       "28536689246cf1d55258a55df6591017f9b9fba45d1f943df37abb18f0db6222",
       R"("})"});
  const auto result = VerifyMacosPairingProposal(
      body, attestation, kGeneration - 1, predecessor, 1500);
  ASSERT_TRUE(result);
  EXPECT_EQ(result->generation, kGeneration);
  EXPECT_EQ(result->expires_at_ms, 2000);
  EXPECT_EQ(result->digest,
            "blake3:"
            "321be1836bd1beb762674df3f8867d949ad0f6154d9b6b1f8c1a7330c74ad693");
  EXPECT_FALSE(VerifyMacosPairingProposal(body, attestation, kGeneration - 1,
                                          std::nullopt, 1500));
  EXPECT_FALSE(VerifyMacosPairingProposal(body, attestation, kGeneration,
                                          predecessor, 1500));
  EXPECT_FALSE(VerifyMacosPairingProposal(body, endpoint, kGeneration - 1,
                                          predecessor, 1500));
  EXPECT_FALSE(VerifyMacosPairingProposal(body, attestation, kGeneration - 1,
                                          predecessor, 2000));
  // The native parser refuses missing scope, malformed bundle identifiers
  // and an input above its byte ceiling before it can become review material.
  for (const auto& malformed : {
           std::pair{std::string("scope:pair"), std::string()},
           std::pair{std::string("com.example.reader"), std::string("com..example")},
           std::pair{std::string("com.example.reader"), "com." + std::string(300, 'x')},
       }) {
    auto invalid = body;
    base::ReplaceFirstSubstringAfterOffset(&invalid, 0, malformed.first,
                                           malformed.second);
    EXPECT_FALSE(VerifyMacosPairingProposal(invalid, attestation, kGeneration - 1,
                                            predecessor, 1500));
  }
  EXPECT_FALSE(VerifyMacosPairingProposal(
      body + std::string(64 * 1024, ' '), attestation, kGeneration - 1,
      predecessor, 1500));
  auto changed = body;
  base::ReplaceFirstSubstringAfterOffset(
      &changed, 0, R"("target_ref":)",
      R"("target_ref":"app:fixture","target_ref":)");
  EXPECT_FALSE(VerifyMacosPairingProposal(changed, attestation, kGeneration - 1,
                                          predecessor, 1500));
  changed = body;
  base::ReplaceFirstSubstringAfterOffset(&changed, 0, "28536689", "28536688");
  EXPECT_FALSE(VerifyMacosPairingProposal(changed, attestation, kGeneration - 1,
                                          predecessor, 1500));
}

}  // namespace
}  // namespace magican::apps_owner
