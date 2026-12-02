// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_replay.h"

#include <limits>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

TEST(MacosReplayTest, RejectsReplayAfterReloadAcrossFullWidthEpochs) {
  constexpr VerifiedMacosNonce permit = {std::numeric_limits<uint64_t>::max(),
                                         "permit:one", 31'000};
  const auto first = AppendMacosNonce(std::nullopt, permit, 1'000);
  ASSERT_TRUE(first);
  EXPECT_EQ(
      R"({"clock_ms":"1000","nonces":[{"epoch":"18446744073709551615","expires_at_ms":"31000","nonce":"permit:one"}],"version":1})",
      *first);
  const auto replay = AppendMacosNonce(*first, permit, 1'100);
  ASSERT_FALSE(replay);
  EXPECT_EQ(ReplayError::kReplayOrCapacity, replay.error());

  const auto renewed =
      AppendMacosNonce(*first, {permit.epoch, "permit:two", 61'000}, 31'000);
  ASSERT_TRUE(renewed);
  EXPECT_EQ(std::string::npos, renewed->find("permit:one"));
}

TEST(MacosReplayTest, RejectsClockRollbackAndAmbiguousJournal) {
  const auto first = AppendMacosNonce(std::nullopt, {1, "one", 31'000}, 1'000);
  ASSERT_TRUE(first);
  const auto clock = AppendMacosNonce(*first, {1, "two", 30'000}, 999);
  ASSERT_FALSE(clock);
  EXPECT_EQ(ReplayError::kInvalidJournal, clock.error());

  const auto corrupt = AppendMacosNonce(
      R"({"clock_ms":"1000","clock_ms":"1001","nonces":[],"version":1})",
      {1, "two", 31'000}, 1'100);
  ASSERT_FALSE(corrupt);
  EXPECT_EQ(ReplayError::kInvalidJournal, corrupt.error());
}

}  // namespace
}  // namespace magican::apps_owner
