// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_pairing_status.h"

#include <array>
#include <limits>
#include <string>

#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

const std::array<uint8_t, 32> kKey = {
    0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15,
    16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
};

TEST(MacosPairingStatusTest, MatchesLegacyPendingAndRecoveryCapabilities) {
  const auto digest = [](char digit) {
    return base::StrCat({"blake3:", std::string(64, digit)});
  };
  const auto proposal = digest('a');
  const auto approval = digest('b');
  const auto finalization = digest('c');
  const MacosPairingStatusBinding pending{
      "setup/42",   std::numeric_limits<uint64_t>::max(),
      "key:2",      proposal,
      std::nullopt, std::nullopt};
  auto active = pending;
  active.approval_digest = approval;
  active.finalization_digest = finalization;

  // Inbound fields can be reordered. The MAC always uses the Rust struct
  // order and full-width integers.
  const std::string common = base::StrCat({
      R"({"generation":18446744073709551615,)",
      R"("schema":"magician.app-macos-host-pairing.v1","setup_id":"setup/42",)",
      R"("key_id":"key:2","issued_at_ms":1000,"expires_at_ms":31000,)",
      R"("proposal_digest":")",
      proposal,
      R"(",)",
  });
  const std::string pending_request = base::StrCat({
      common,
      R"("signature":")",
      "e6f3bef6eb6c27f253676774a0f600999b8f341e0e086d4362c45589ccd4a912",
      R"("})",
  });
  const std::string active_request = base::StrCat({
      common,
      R"("approval_digest":")",
      approval,
      R"(","finalization_digest":")",
      finalization,
      R"(","signature":")",
      "5e8e0235d791e49c9196715b0b4d9574c13fa98c6577ff432036035047ca38ea",
      R"("})",
  });
  EXPECT_TRUE(VerifyMacosPairingStatus(pending_request, pending, kKey, 1000));
  EXPECT_TRUE(VerifyMacosPairingStatus(active_request, active, kKey, 30999));
  EXPECT_FALSE(VerifyMacosPairingStatus(pending_request, active, kKey, 1000));
  EXPECT_FALSE(VerifyMacosPairingStatus(active_request, pending, kKey, 1000));
  EXPECT_FALSE(VerifyMacosPairingStatus(active_request, active, kKey, 31000));

  auto invalid = active_request;
  base::ReplaceFirstSubstringAfterOffset(
      &invalid, 0, R"("setup_id":)", R"("setup_id":"setup/42","setup_id":)");
  EXPECT_FALSE(VerifyMacosPairingStatus(invalid, active, kKey, 1000));
  invalid = active_request;
  base::ReplaceFirstSubstringAfterOffset(&invalid, 0, "18446744073709551615",
                                         "18446744073709551616");
  EXPECT_FALSE(VerifyMacosPairingStatus(invalid, active, kKey, 1000));
  invalid = active_request;
  base::ReplaceFirstSubstringAfterOffset(&invalid, 0, "5e8e0235", "6e8e0235");
  EXPECT_FALSE(VerifyMacosPairingStatus(invalid, active, kKey, 1000));
}

}  // namespace
}  // namespace magican::apps_owner
