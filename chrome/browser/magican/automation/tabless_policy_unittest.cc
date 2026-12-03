// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/tabless_policy.h"

#include <map>
#include <string>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::automation::tabless {
namespace {

TEST(MagicanTablessPolicyTest, KeySpaceIsNegative) {
  EXPECT_TRUE(IsTablessKey(-1));
  EXPECT_FALSE(IsTablessKey(0));
  EXPECT_FALSE(IsTablessKey(1));
}

TEST(MagicanTablessPolicyTest, SizeDefaultsAndClamps) {
  EXPECT_EQ(gfx::Size(1280, 800), ClampSize(std::nullopt, std::nullopt));
  EXPECT_EQ(gfx::Size(1280, 800), ClampSize(0, -5));
  EXPECT_EQ(gfx::Size(320, 240), ClampSize(10, 10));
  EXPECT_EQ(gfx::Size(3840, 2160), ClampSize(100000, 100000));
  EXPECT_EQ(gfx::Size(1024, 768), ClampSize(1024, 768));
}

TEST(MagicanTablessPolicyTest, PartitionNameIsLowercaseSlot) {
  EXPECT_EQ("slot0", PartitionName(0));
  EXPECT_EQ("slot3", PartitionName(3));
}

TEST(MagicanTablessPolicyTest, ReasonNames) {
  EXPECT_EQ("idle", ReclaimReasonName(ReclaimReason::kIdle));
  EXPECT_EQ("orphaned", ReclaimReasonName(ReclaimReason::kOrphaned));
  EXPECT_EQ("memory", ReclaimReasonName(ReclaimReason::kMemory));
  EXPECT_EQ("limit", ReclaimReasonName(ReclaimReason::kLimit));
}

TEST(MagicanTablessPolicyTest, PressureRefusesNewWork) {
  EXPECT_TRUE(AcceptsNewWork(Pressure::kNone));
  EXPECT_FALSE(AcceptsNewWork(Pressure::kModerate));
  EXPECT_FALSE(AcceptsNewWork(Pressure::kCritical));
}

TEST(MagicanTablessPolicyTest, BusiestLaneTiesBreakByName) {
  EXPECT_EQ(std::nullopt, BusiestLane({}));
  EXPECT_EQ("b", BusiestLane({{"a", 1}, {"b", 3}, {"c", 2}}));
  EXPECT_EQ("a", BusiestLane({{"a", 2}, {"b", 2}}));
}

TEST(MagicanTablessSlotPoolTest, ReserveIsIdempotentPerLane) {
  SlotPool pool(2);
  EXPECT_EQ(0, pool.Reserve("a"));
  EXPECT_EQ(0, pool.Reserve("a"));
  EXPECT_EQ(1, pool.Reserve("b"));
  EXPECT_EQ(std::nullopt, pool.Reserve("c"));
  EXPECT_EQ(0u, pool.FreeCount());
}

TEST(MagicanTablessSlotPoolTest, ReleasedSlotIsNotReusedBeforeTheWipe) {
  SlotPool pool(1);
  ASSERT_EQ(0, pool.Reserve("a"));
  EXPECT_EQ(0, pool.Release("a"));
  EXPECT_TRUE(pool.IsDraining(0));
  EXPECT_EQ(std::nullopt, pool.SlotOf("a"));
  // Draining: a new lane, or the same lane again, waits for the wipe.
  EXPECT_EQ(std::nullopt, pool.Reserve("b"));
  EXPECT_EQ(std::nullopt, pool.Reserve("a"));
  pool.FinishWipe(0, /*ok=*/true);
  EXPECT_FALSE(pool.IsDraining(0));
  EXPECT_EQ(0, pool.Reserve("b"));
}

TEST(MagicanTablessSlotPoolTest, FailedWipeRetiresTheSlot) {
  SlotPool pool(2);
  ASSERT_EQ(0, pool.Reserve("a"));
  pool.Release("a");
  pool.FinishWipe(0, /*ok=*/false);
  EXPECT_EQ(1u, pool.FreeCount());
  EXPECT_EQ(1, pool.Reserve("b"));
  EXPECT_EQ(std::nullopt, pool.Reserve("c"));
}

TEST(MagicanTablessSlotPoolTest, WipeOfAHeldOrFreeSlotIsIgnored) {
  SlotPool pool(2);
  ASSERT_EQ(0, pool.Reserve("a"));
  pool.FinishWipe(0, /*ok=*/false);
  EXPECT_EQ(0, pool.SlotOf("a"));
  pool.FinishWipe(1, /*ok=*/false);
  pool.FinishWipe(7, /*ok=*/true);
  EXPECT_EQ(1u, pool.FreeCount());
  EXPECT_EQ(std::nullopt, pool.Release("nobody"));
}

TEST(MagicanTablessSlotPoolTest, ResetFreesEverySlot) {
  SlotPool pool(2);
  ASSERT_EQ(0, pool.Reserve("a"));
  ASSERT_EQ(1, pool.Reserve("b"));
  pool.Release("b");
  pool.FinishWipe(1, /*ok=*/false);
  pool.Reset();
  EXPECT_EQ(2u, pool.FreeCount());
  EXPECT_EQ(std::nullopt, pool.SlotOf("a"));
  EXPECT_EQ(0, pool.Reserve("c"));
}

}  // namespace
}  // namespace magican::automation::tabless
