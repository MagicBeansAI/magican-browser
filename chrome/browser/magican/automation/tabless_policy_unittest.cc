// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/tabless_policy.h"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/feature_list.h"
#include "build/build_config.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::automation::tabless {
namespace {

// X1 T5 r1 I-2: the signed Mac app takes no flags, so the feature T5's
// engine cutover needs is on by default there (and only there).
TEST(MagicanTablessPolicyTest, FeatureOnByDefaultOnMacOnly) {
#if BUILDFLAG(IS_MAC)
  EXPECT_EQ(base::FEATURE_ENABLED_BY_DEFAULT,
            kMagicanTablessLanes.default_state);
#else
  EXPECT_EQ(base::FEATURE_DISABLED_BY_DEFAULT,
            kMagicanTablessLanes.default_state);
#endif
}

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
  EXPECT_EQ("slot0", PartitionName(0, /*isolated=*/false));
  EXPECT_EQ("slot3", PartitionName(3, /*isolated=*/false));
}

// Contract v1.3.1: an isolated visible lane's slot has a partition of its
// own kind, so a slot that changes kind never reuses the other's jar.
TEST(MagicanTablessPolicyTest, IsolatedPartitionNameHasItsOwnPrefix) {
  EXPECT_EQ("isolated0", PartitionName(0, /*isolated=*/true));
  EXPECT_EQ("isolated3", PartitionName(3, /*isolated=*/true));
  EXPECT_TRUE(PartitionName(2, /*isolated=*/true)
                  .starts_with(kIsolatedPartitionPrefix));
  EXPECT_FALSE(PartitionName(2, /*isolated=*/false)
                   .starts_with(kIsolatedPartitionPrefix));
}

TEST(MagicanTablessPolicyTest, IsolatedGrantRefusalsAreFixedAndOrdered) {
  IsolatedGrantRequest ok;
  ok.surface = "own_window";
  ok.partition = "isolated";
  ok.available = true;
  EXPECT_EQ(std::nullopt, IsolatedGrantRefusal(ok));

  IsolatedGrantRequest request = ok;
  request.partition = "shared";
  request.surface = "tabless";
  request.headless = true;
  request.available = false;
  // An unknown partition first: nothing else about it is read.
  EXPECT_EQ("unknown partition", IsolatedGrantRefusal(request));
  request.partition = "";
  EXPECT_EQ("unknown partition", IsolatedGrantRefusal(request));

  request.partition = "isolated";
  EXPECT_EQ("partition isolated needs surface own_window",
            IsolatedGrantRefusal(request));
  request.surface = "";
  EXPECT_EQ("partition isolated needs surface own_window",
            IsolatedGrantRefusal(request));
  request.surface = "in_window";
  EXPECT_EQ("partition isolated needs surface own_window",
            IsolatedGrantRefusal(request));

  request.surface = "own_window";
  EXPECT_EQ("no window on a headless browser", IsolatedGrantRefusal(request));
  request.headless = false;
  EXPECT_EQ("isolated lanes are unavailable", IsolatedGrantRefusal(request));
  request.available = true;
  EXPECT_EQ(std::nullopt, IsolatedGrantRefusal(request));
}

// C1 05:50: only a tab the user keeps waits out the notice.
TEST(MagicanTablessPolicyTest, KeptThroughCloseOnlyForTheUsersTabs) {
  // The lane's own tab closes at once, whatever ended the run.
  EXPECT_FALSE(KeptThroughClose(false, true, std::nullopt));
  EXPECT_FALSE(KeptThroughClose(false, true, false));
  // The user took it, keepTabs left it, or the lane no longer owns it.
  EXPECT_TRUE(KeptThroughClose(true, true, std::nullopt));
  EXPECT_TRUE(KeptThroughClose(false, true, true));
  EXPECT_TRUE(KeptThroughClose(false, false, std::nullopt));
  EXPECT_TRUE(KeptThroughClose(true, false, false));
}

TEST(MagicanTablessPolicyTest, CloseNoticeTextAndDelayAreFixed) {
  EXPECT_EQ("This Magican window is closing; its pages were temporary",
            kCloseNoticeText);
  EXPECT_EQ(base::Seconds(3), kCloseNoticeDelay);
}

// Each kept tab is noticed once and comes due exactly kCloseNoticeDelay
// after its notice; nothing is due early, nothing twice.
TEST(MagicanTablessCloseNoticesTest, DueAfterTheFixedDelayOnce) {
  CloseNotices notices;
  const base::TimeTicks start = base::TimeTicks() + base::Seconds(100);
  EXPECT_TRUE(notices.empty());
  EXPECT_EQ(std::nullopt, notices.NextDeadline());
  EXPECT_TRUE(notices.Add(7, start));
  EXPECT_TRUE(notices.Add(9, start + base::Seconds(1)));
  // A second notice of the same tab (a second close request) is refused
  // and does not move its deadline.
  EXPECT_FALSE(notices.Add(7, start + base::Seconds(2)));
  EXPECT_EQ(start + base::Seconds(3), notices.NextDeadline());

  EXPECT_TRUE(notices.TakeDue(start + base::Milliseconds(2999)).empty());
  EXPECT_EQ(std::vector<TabKey>({7}),
            notices.TakeDue(start + base::Seconds(3)));
  EXPECT_EQ(start + base::Seconds(4), notices.NextDeadline());
  EXPECT_TRUE(notices.TakeDue(start + base::Seconds(3)).empty());
  EXPECT_EQ(std::vector<TabKey>({9}),
            notices.TakeDue(start + base::Seconds(10)));
  EXPECT_TRUE(notices.empty());
  // Once due and taken, a tab may be noticed again (a later run).
  EXPECT_TRUE(notices.Add(7, start + base::Seconds(20)));
}

// X1 T5 r1 I-3 and r2: a due notice closes only the contents it noticed,
// only while that contents is still in the retiring partition, and only
// while the drain it was queued for is current.
TEST(MagicanTablessPolicyTest, NoticeDeliveryIsBoundToContentsAndPartition) {
  EXPECT_EQ(NoticeDelivery::kClose,
            DecideNoticeDelivery(true, true, true, true));
  // A later reservation or drain of the slot: an old notice does nothing,
  // whatever else holds.
  EXPECT_EQ(NoticeDelivery::kStaleDrain,
            DecideNoticeDelivery(false, true, true, true));
  // The user closed the tab or its window during the delay.
  EXPECT_EQ(NoticeDelivery::kGone,
            DecideNoticeDelivery(true, false, false, false));
  // A discard swapped the tab's contents: the replacement is not closed.
  EXPECT_EQ(NoticeDelivery::kSwapped,
            DecideNoticeDelivery(true, true, false, true));
  EXPECT_EQ(NoticeDelivery::kSwapped,
            DecideNoticeDelivery(true, true, false, false));
  // The same contents, in another jar: not the retiring lane's.
  EXPECT_EQ(NoticeDelivery::kForeignPartition,
            DecideNoticeDelivery(true, true, true, false));
}

// X1 T5 r2 I-3: work posted for one drain of a slot is a no-op once the slot
// was wiped, reserved by a later run and is draining again; the later drain's
// own work still applies.
TEST(MagicanTablessSlotPoolTest, DrainGenerationRetiresOldWork) {
  SlotPool pool(1);
  ASSERT_EQ(0, pool.Reserve("first", /*isolated=*/true));
  const uint64_t held = pool.Generation(0);
  EXPECT_FALSE(pool.IsCurrentDrain(0, held));
  ASSERT_EQ(0, pool.Release("first"));
  const uint64_t first_drain = pool.Generation(0);
  EXPECT_NE(held, first_drain);
  EXPECT_TRUE(pool.IsCurrentDrain(0, first_drain));
  pool.FinishWipe(0, /*ok=*/true);
  // Free: no drain is current.
  EXPECT_FALSE(pool.IsCurrentDrain(0, first_drain));
  ASSERT_EQ(0, pool.Reserve("second", /*isolated=*/true));
  EXPECT_FALSE(pool.IsCurrentDrain(0, first_drain));
  ASSERT_EQ(0, pool.Release("second"));
  const uint64_t second_drain = pool.Generation(0);
  // The slot drains again, but the first run's callback is retired.
  EXPECT_TRUE(pool.IsDraining(0));
  EXPECT_FALSE(pool.IsCurrentDrain(0, first_drain));
  EXPECT_TRUE(pool.IsCurrentDrain(0, second_drain));
  // A Reset retires every drain.
  pool.Reset();
  EXPECT_FALSE(pool.IsCurrentDrain(0, second_drain));
  EXPECT_FALSE(pool.IsCurrentDrain(-1, 0));
  EXPECT_FALSE(pool.IsCurrentDrain(5, 0));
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

// Contract v1.3.1: isolated visible lanes take slots from the same pool, so
// tab-less and isolated lanes together never exceed it.
TEST(MagicanTablessSlotPoolTest, IsolatedLanesShareThePool) {
  SlotPool pool(2);
  EXPECT_EQ(0, pool.Reserve("tabless"));
  EXPECT_EQ(1, pool.Reserve("isolated", /*isolated=*/true));
  EXPECT_EQ(std::nullopt, pool.Reserve("third", /*isolated=*/true));
  EXPECT_EQ(std::nullopt, pool.Reserve("fourth"));
  EXPECT_FALSE(pool.IsIsolated(0));
  EXPECT_TRUE(pool.IsIsolated(1));
  // A repeat reservation keeps the slot and its kind.
  EXPECT_EQ(1, pool.Reserve("isolated", /*isolated=*/false));
  EXPECT_TRUE(pool.IsIsolated(1));
}

// The kind names the partition the wipe clears, so it outlives the
// release, and a free slot takes the kind of its next reservation.
TEST(MagicanTablessSlotPoolTest, SlotKindHoldsUntilTheNextReservation) {
  SlotPool pool(1);
  ASSERT_EQ(0, pool.Reserve("a", /*isolated=*/true));
  EXPECT_EQ(0, pool.Release("a"));
  EXPECT_TRUE(pool.IsDraining(0));
  EXPECT_TRUE(pool.IsIsolated(0));
  // Released once: a second release frees nothing more.
  EXPECT_EQ(std::nullopt, pool.Release("a"));
  pool.FinishWipe(0, /*ok=*/true);
  EXPECT_TRUE(pool.IsIsolated(0));
  // A second wipe report of a free slot changes nothing.
  pool.FinishWipe(0, /*ok=*/false);
  EXPECT_EQ(1u, pool.FreeCount());
  ASSERT_EQ(0, pool.Reserve("b"));
  EXPECT_FALSE(pool.IsIsolated(0));
  EXPECT_FALSE(pool.IsIsolated(-1));
  EXPECT_FALSE(pool.IsIsolated(9));
}

TEST(MagicanTablessSlotPoolTest, ResetFreesEverySlot) {
  SlotPool pool(2);
  ASSERT_EQ(0, pool.Reserve("a"));
  ASSERT_EQ(1, pool.Reserve("b"));
  pool.Release("b");
  pool.FinishWipe(1, /*ok=*/false);
  pool.Reset();
  EXPECT_EQ(2u, pool.FreeCount());
  EXPECT_FALSE(pool.IsIsolated(0));
  EXPECT_EQ(std::nullopt, pool.SlotOf("a"));
  EXPECT_EQ(0, pool.Reserve("c"));
}

}  // namespace
}  // namespace magican::automation::tabless
