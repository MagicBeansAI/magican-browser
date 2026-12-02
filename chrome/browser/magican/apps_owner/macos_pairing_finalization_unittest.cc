// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_pairing_finalization.h"

#include <array>
#include <limits>
#include <string>

#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

TEST(MacosPairingFinalizationTest, RecoversAnExactCommittedTransition) {
  const auto digest = [](char digit) {
    return base::StrCat({"blake3:", std::string(64, digit)});
  };
  const std::string proposal = digest('a');
  const std::string approval = digest('b');
  const std::string profile = digest('c');
  const std::string implementation = digest('d');
  constexpr auto kGeneration = std::numeric_limits<uint64_t>::max();
  const MacosApprovedPairing binding{"setup:42", kGeneration, "key:42",
                                     "scope:42", proposal,    approval,
                                     1000,       3000};
  std::array<uint8_t, 32> key{};
  ASSERT_TRUE(base::HexStringToSpan(
      "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key));
  const std::string request = base::StrCat(
      {R"({"schema":"magician.app-macos-host-pairing.v1",)",
       R"("setup_id":"setup:42","generation":18446744073709551615,)",
       R"("key_id":"key:42","scope_binding_ref":"scope:42","proposal_digest":")",
       proposal, R"(","approval_digest":")", approval,
       R"(","owner_profile_digest":")", profile,
       R"(","owner_implementation_digest":")", implementation,
       R"(","finalized_at_ms":2000,"signature":")",
       "ffb31d8c3e60a39403d9bfdc5fbf9c285f6f6e7df306b9f53292435f590abce1",
       R"("})"});
  const auto result =
      VerifyMacosPairingFinalization(request, binding, key, 30000);
  ASSERT_TRUE(result);
  EXPECT_EQ(result->json, request);
  EXPECT_EQ(result->digest,
            "blake3:"
            "05c9f6a08cb9467e02fd2c38a9d915268729ae8ca50d440df938c1d0ec0edd7e");
  EXPECT_EQ(result->finalized_at_ms, 2000);
  EXPECT_EQ(result->owner_profile_digest, profile);
  EXPECT_EQ(result->owner_implementation_digest, implementation);

  auto invalid = binding;
  invalid.expires_at_ms = 2000;
  EXPECT_FALSE(VerifyMacosPairingFinalization(request, invalid, key, 30000));
  invalid = binding;
  invalid.approval_digest = profile;
  EXPECT_FALSE(VerifyMacosPairingFinalization(request, invalid, key, 30000));
  base::span(key)[0] = 1;
  EXPECT_FALSE(VerifyMacosPairingFinalization(request, binding, key, 30000));
}

}  // namespace
}  // namespace magican::apps_owner
