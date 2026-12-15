// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/left_loom_coordinator.h"

#include "chrome/browser/ui/views/frame/rail_hover_dwell.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican {
namespace {

using Dock = LeftLoomCoordinator::Dock;

TEST(LeftLoomCoordinatorTest, RailsFoldIndependently) {
  LeftLoomCoordinator coordinator;
  coordinator.SetTabsEnabled(true, /*tabs_prefer_collapsed=*/false);
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);
  EXPECT_EQ(coordinator.dock(), Dock::kTabs);

  coordinator.RequestLoomExpansion(true);
  EXPECT_EQ(coordinator.dock(), Dock::kBoth);
  EXPECT_FALSE(coordinator.ShouldFoldTabs());

  coordinator.RequestTabsCollapse(true);
  EXPECT_EQ(coordinator.dock(), Dock::kLoom);
  EXPECT_TRUE(coordinator.ShouldFoldTabs());

  coordinator.RequestLoomExpansion(false);
  EXPECT_EQ(coordinator.dock(), Dock::kNone);
  EXPECT_TRUE(coordinator.ShouldFoldTabs());

  coordinator.RequestTabsCollapse(false);
  EXPECT_EQ(coordinator.dock(), Dock::kTabs);
  EXPECT_FALSE(coordinator.ShouldFoldTabs());
}

TEST(LeftLoomCoordinatorTest, OrientationAndAvailability) {
  LeftLoomCoordinator first;
  LeftLoomCoordinator second;
  first.SetTabsEnabled(true, /*tabs_prefer_collapsed=*/true);
  first.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/true);
  first.RequestLoomExpansion(true);

  first.SetTabsEnabled(false, /*tabs_prefer_collapsed=*/true);
  EXPECT_EQ(first.dock(), Dock::kLoom);
  EXPECT_FALSE(first.ShouldFoldTabs());
  EXPECT_EQ(second.dock(), Dock::kNone);
  EXPECT_EQ(second.ReservedWidth(1000, 200), 0);

  first.SetTabsEnabled(true, /*tabs_prefer_collapsed=*/true);
  EXPECT_EQ(first.dock(), Dock::kLoom);
  EXPECT_TRUE(first.ShouldFoldTabs());

  first.SetLoomAvailable(false, /*tabs_prefer_collapsed=*/false);
  EXPECT_EQ(first.dock(), Dock::kTabs);
  EXPECT_FALSE(first.ShouldFoldTabs());
  EXPECT_EQ(first.ReservedWidth(1000, 200), 0);
}

TEST(LeftLoomCoordinatorTest, RailWidthPreservesPageBudgetAndDockChoice) {
  LeftLoomCoordinator coordinator;
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);
  coordinator.RequestLoomExpansion(true);

  EXPECT_EQ(coordinator.ReservedWidth(1160, 200), 262);
  coordinator.SetPreferredWidth(540);
  EXPECT_EQ(coordinator.ReservedWidth(1160, 200), 360);
  EXPECT_EQ(coordinator.ReservedWidth(1159, 200), 58);
  EXPECT_EQ(coordinator.ReservedWidth(859, 200), 58);
  EXPECT_EQ(coordinator.ReservedWidth(257, 200), 0);
  EXPECT_EQ(coordinator.dock(), Dock::kLoom);
  EXPECT_EQ(coordinator.ReservedWidth(1160, 200), 360);

  coordinator.SetPreferredWidth(100);
  EXPECT_EQ(coordinator.ReservedWidth(1160, 200), 220);
}

TEST(LeftLoomCoordinatorTest, DockFoldReservesTargetAndPaintsLerpOnce) {
  LeftLoomCoordinator coordinator;
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);
  coordinator.RequestLoomExpansion(true);
  ASSERT_EQ(coordinator.ReservedWidth(1160, 200), 262);
  EXPECT_EQ(coordinator.PaintedDockWidth(), 262);

  coordinator.RequestLoomExpansion(false);
  EXPECT_FALSE(coordinator.SetDockProgress(262, 0.0));
  EXPECT_EQ(coordinator.ReservedWidth(1160, 200), 262);
  EXPECT_FALSE(coordinator.SetDockProgress(262, 0.5));
  EXPECT_EQ(coordinator.ReservedWidth(1160, 200), 262);
  EXPECT_EQ(coordinator.PaintedDockWidth(1160, 200), 160);
  EXPECT_EQ(coordinator.PaintedDockWidth(), 160);
  EXPECT_TRUE(coordinator.SetDockProgress(262, 1.0));
  EXPECT_EQ(coordinator.ReservedWidth(1160, 200), 58);
  EXPECT_EQ(coordinator.PaintedDockWidth(), 58);
}

TEST(LeftLoomCoordinatorTest, BothRailsRestoreWithoutBypassingPageBudget) {
  LeftLoomCoordinator coordinator;
  coordinator.SetTabsEnabled(true, /*tabs_prefer_collapsed=*/false);
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);
  ASSERT_TRUE(coordinator.RestoreDock("both"));
  EXPECT_EQ(coordinator.dock(), Dock::kBoth);
  EXPECT_STREQ(coordinator.DockForSession(), "both");
  EXPECT_FALSE(coordinator.ShouldFoldTabs());
  EXPECT_EQ(LeftLoomCoordinator::kDefaultWidth,
            coordinator.ReservedWidth(1160, 200));
  EXPECT_EQ(LeftLoomCoordinator::kFoldedWidth,
            coordinator.ReservedWidth(800, 200));
  ASSERT_TRUE(coordinator.RestoreDock("loom"));
  EXPECT_TRUE(coordinator.ShouldFoldTabs());
}

TEST(LeftLoomCoordinatorTest, MaximumWidthsAndHysteresisKeepLastOpenedRail) {
  LeftLoomCoordinator coordinator;
  coordinator.SetTabsEnabled(true, /*tabs_prefer_collapsed=*/false);
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);
  coordinator.RequestLoomExpansion(true);
  constexpr int kTabsFolded = 56;
  constexpr int kTabsMaximum = 400;
  constexpr int kBoth = LeftLoomCoordinator::kPreferredPageWidth +
                        LeftLoomCoordinator::kMaxOpenWidth + kTabsMaximum +
                        2 * LeftLoomCoordinator::kCompanionRailGap;
  auto update = [&](int width) {
    coordinator.UpdatePageBudget(width, kTabsFolded, kTabsMaximum);
  };
  update(kBoth);
  EXPECT_TRUE(coordinator.IsLoomDocked());
  EXPECT_FALSE(coordinator.ShouldFoldTabs());

  update(kBoth - 1);
  EXPECT_TRUE(coordinator.IsLoomDocked());
  EXPECT_TRUE(coordinator.ShouldFoldTabs());
  EXPECT_EQ(coordinator.dock(), Dock::kBoth);
  update(kBoth + 23);
  EXPECT_TRUE(coordinator.ShouldFoldTabs());
  update(kBoth + 24);
  EXPECT_FALSE(coordinator.ShouldFoldTabs());

  update(kBoth - 1);
  coordinator.RequestTabsCollapse(false);
  update(kBoth - 1);
  EXPECT_FALSE(coordinator.IsLoomDocked());
  EXPECT_FALSE(coordinator.ShouldFoldTabs());
  EXPECT_EQ(coordinator.dock(), Dock::kBoth);
}

TEST(LeftLoomCoordinatorTest, ExplicitLoomOpenUsesMaximumCompanionBudget) {
  LeftLoomCoordinator coordinator;
  coordinator.SetTabsEnabled(true, /*tabs_prefer_collapsed=*/false);
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);
  constexpr int kFoldedTabs = 56;
  constexpr int kMaxTabs = 400;

  EXPECT_FALSE(coordinator.CanOpenLoom(1280, kMaxTabs));
  EXPECT_FALSE(coordinator.CanOpenLoom(1575, kMaxTabs));
  EXPECT_TRUE(coordinator.CanOpenLoom(1576, kMaxTabs));
  coordinator.RequestLoomExpansion(true);
  coordinator.UpdatePageBudget(1576, kFoldedTabs, kMaxTabs);
  EXPECT_TRUE(coordinator.IsLoomDocked());
  EXPECT_FALSE(coordinator.ShouldFoldTabs());
}

TEST(LeftLoomCoordinatorTest, ShortcutFitsLoomBesideFoldedTabs) {
  LeftLoomCoordinator coordinator;
  coordinator.SetTabsEnabled(true, /*tabs_prefer_collapsed=*/false);
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);
  constexpr int kFoldedTabs = 56;
  constexpr int kMaxTabs = 400;
  constexpr int kSingleRailThreshold =
      LeftLoomCoordinator::kPreferredPageWidth +
      2 * LeftLoomCoordinator::kCompanionRailGap +
      LeftLoomCoordinator::kMaxOpenWidth + kFoldedTabs;

  EXPECT_FALSE(coordinator.CanFitLoomBesideFoldedTabs(kSingleRailThreshold - 1,
                                                      kFoldedTabs));
  EXPECT_TRUE(coordinator.CanFitLoomBesideFoldedTabs(kSingleRailThreshold,
                                                     kFoldedTabs));
  EXPECT_FALSE(coordinator.CanOpenLoom(kSingleRailThreshold, kMaxTabs));
  coordinator.RequestLoomExpansion(true);
  coordinator.UpdatePageBudget(kSingleRailThreshold, kFoldedTabs, kMaxTabs);
  EXPECT_TRUE(coordinator.IsLoomDocked());
  EXPECT_TRUE(coordinator.ShouldFoldTabs());
}

TEST(LeftLoomCoordinatorTest, PinWidthShortfallMatchesExplicitAdmission) {
  LeftLoomCoordinator coordinator;
  constexpr int kMaxTabs = 400;
  constexpr int kNarrow = 1150;
  coordinator.SetTabsEnabled(true, /*tabs_prefer_collapsed=*/false);
  EXPECT_EQ(coordinator.LoomPinWidthShortfall(kNarrow, kMaxTabs), std::nullopt);
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);

  const auto shortfall = coordinator.LoomPinWidthShortfall(kNarrow, kMaxTabs);
  ASSERT_TRUE(shortfall.has_value());
  ASSERT_GT(*shortfall, 0);
  EXPECT_EQ(
      coordinator.LoomPinWidthShortfall(kNarrow + *shortfall - 1, kMaxTabs), 1);
  EXPECT_FALSE(coordinator.CanOpenLoom(kNarrow + *shortfall - 1, kMaxTabs));
  EXPECT_TRUE(coordinator.CanOpenLoom(kNarrow + *shortfall, kMaxTabs));

  coordinator.SetThreadOnLeft(true);
  EXPECT_EQ(coordinator.LoomPinWidthShortfall(2000, kMaxTabs), std::nullopt);
  EXPECT_FALSE(coordinator.CanOpenLoom(2000, kMaxTabs));
}

TEST(LeftLoomCoordinatorTest, BothPinsReserveMaximumWidthsWithFoldedRails) {
  LeftLoomCoordinator coordinator;
  constexpr int kMaximumTabs = 400;
  constexpr int kBothRailThreshold =
      LeftLoomCoordinator::kPreferredPageWidth +
      2 * LeftLoomCoordinator::kCompanionRailGap +
      LeftLoomCoordinator::kMaxOpenWidth + kMaximumTabs;
  coordinator.SetTabsEnabled(true, /*tabs_prefer_collapsed=*/true);
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/true);
  ASSERT_EQ(coordinator.dock(), Dock::kNone);
  ASSERT_TRUE(coordinator.ShouldFoldTabs());
  ASSERT_FALSE(coordinator.IsLoomDocked());
  EXPECT_EQ(
      coordinator.LoomPinWidthShortfall(kBothRailThreshold - 64, kMaximumTabs),
      64);
  EXPECT_EQ(
      coordinator.TabsPinWidthShortfall(kBothRailThreshold - 64, kMaximumTabs),
      64);
  EXPECT_EQ(
      coordinator.LoomPinWidthShortfall(kBothRailThreshold - 1, kMaximumTabs),
      1);
  EXPECT_EQ(
      coordinator.TabsPinWidthShortfall(kBothRailThreshold - 1, kMaximumTabs),
      1);
  EXPECT_EQ(coordinator.LoomPinWidthShortfall(kBothRailThreshold, kMaximumTabs),
            0);
  EXPECT_EQ(coordinator.TabsPinWidthShortfall(kBothRailThreshold, kMaximumTabs),
            0);

  coordinator.SetThreadOnLeft(true);
  EXPECT_EQ(
      coordinator.TabsPinWidthShortfall(kBothRailThreshold - 1, kMaximumTabs),
      0);
  EXPECT_EQ(coordinator.LoomPinWidthShortfall(kBothRailThreshold, kMaximumTabs),
            std::nullopt);
}

TEST(LeftLoomCoordinatorTest, LoomPinWithoutVerticalTabs) {
  LeftLoomCoordinator coordinator;
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);
  constexpr int kMaxTabs = 400;
  constexpr int kThreshold = LeftLoomCoordinator::kPreferredPageWidth +
                             LeftLoomCoordinator::kMaxOpenWidth +
                             LeftLoomCoordinator::kCompanionRailGap;
  EXPECT_EQ(coordinator.LoomPinWidthShortfall(kThreshold - 1, kMaxTabs), 1);
  EXPECT_EQ(coordinator.LoomPinWidthShortfall(kThreshold, kMaxTabs), 0);
  EXPECT_EQ(coordinator.TabsPinWidthShortfall(kThreshold - 1, kMaxTabs), 0);
}

TEST(LeftLoomCoordinatorTest, PeekPreservesReservedWidth) {
  LeftLoomCoordinator coordinator;
  coordinator.SetTabsEnabled(true, /*tabs_prefer_collapsed=*/false);
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);
  EXPECT_EQ(coordinator.dock(), Dock::kTabs);
  const int reserved = coordinator.ReservedWidth(840, 200);
  EXPECT_EQ(reserved, 58);

  coordinator.SetLoomPeeking(true);
  coordinator.SetPeekProgress(1.0);
  EXPECT_EQ(coordinator.dock(), Dock::kTabs);
  EXPECT_EQ(coordinator.ReservedWidth(840, 200), reserved);
  EXPECT_EQ(coordinator.PaintedWidth(reserved, 840), 262);
  EXPECT_EQ(coordinator.PaintedWidth(reserved, 200), 200);
  EXPECT_EQ(coordinator.PaintedWidth(0, 0), 0);

  coordinator.SetLoomPeeking(false);
  coordinator.SetPeekProgress(0.0);
  EXPECT_EQ(coordinator.PaintedWidth(reserved, 840), reserved);
}

TEST(LeftLoomCoordinatorTest, ExplicitPeekPaintsWithoutReservingPageWidth) {
  LeftLoomCoordinator coordinator;
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/true);
  EXPECT_EQ(coordinator.ReservedWidth(230, 200), 0);
  EXPECT_EQ(coordinator.PaintedWidth(0, 230), 0);

  coordinator.SetLoomPeeking(true);
  EXPECT_EQ(coordinator.PaintedWidth(0, 230), 1);
  coordinator.SetPeekProgress(1.0);
  EXPECT_EQ(coordinator.PaintedWidth(0, 230), 230);
  EXPECT_EQ(coordinator.ReservedWidth(230, 200), 0);

  coordinator.SetLoomPeeking(false);
  coordinator.SetPeekProgress(0.0);
  EXPECT_EQ(coordinator.PaintedWidth(0, 230), 0);
}

TEST(LeftLoomCoordinatorTest, RestoresExplicitSelectionOnlyWhenAvailable) {
  LeftLoomCoordinator coordinator;
  EXPECT_FALSE(coordinator.RestoreDock("loom"));
  coordinator.SetTabsEnabled(true, /*tabs_prefer_collapsed=*/false);
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);
  EXPECT_FALSE(coordinator.RestoreDock("garbage"));
  EXPECT_EQ(coordinator.dock(), Dock::kTabs);
  EXPECT_TRUE(coordinator.RestoreDock("loom"));
  EXPECT_STREQ(coordinator.DockForSession(), "loom");
  coordinator.SetTabsEnabled(false, /*tabs_prefer_collapsed=*/false);
  EXPECT_TRUE(coordinator.RestoreDock("tabs"));
  EXPECT_EQ(coordinator.dock(), Dock::kNone);
}

TEST(LeftLoomCoordinatorTest, LeftThreadRequiresAnExplicitMoveBeforeOpening) {
  LeftLoomCoordinator coordinator;
  coordinator.SetTabsEnabled(true, /*tabs_prefer_collapsed=*/false);
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);
  coordinator.RequestLoomExpansion(true);
  coordinator.SetThreadOnLeft(true);
  EXPECT_EQ(coordinator.ReservedWidth(1160, 200), 58);
  EXPECT_FALSE(coordinator.ShouldFoldTabs());
  coordinator.SetPeekProgress(1.0);
  EXPECT_EQ(coordinator.PaintedWidth(58, 1024), 58);

  coordinator.SetThreadOnLeft(false);
  EXPECT_EQ(coordinator.ReservedWidth(1160, 200), 262);
  EXPECT_FALSE(coordinator.ShouldFoldTabs());
}

TEST(LeftLoomCoordinatorTest, DockProgressInterpolatesAndClamps) {
  LeftLoomCoordinator coordinator;
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);
  coordinator.RequestLoomExpansion(true);
  coordinator.SetDockProgress(58, 0.5);
  EXPECT_EQ(coordinator.PaintedDockWidth(1160, 200), 160);
  EXPECT_EQ(coordinator.ReservedWidth(1160, 200), 262);
  EXPECT_EQ(coordinator.ReservedWidth(858, 200), 58);
  coordinator.SetDockProgress(58, 1.0);
  EXPECT_EQ(coordinator.ReservedWidth(1160, 200), 262);
}

TEST(LeftLoomCoordinatorTest, DeferredFoldKeepsTheCurrentPageFloor) {
  LeftLoomCoordinator coordinator;
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);
  coordinator.RequestLoomExpansion(true);
  const int open = coordinator.ReservedWidth(1160, 200);
  ASSERT_GT(open, LeftLoomCoordinator::kFoldedWidth);
  coordinator.RequestLoomExpansion(false);
  EXPECT_FALSE(coordinator.SetDockProgress(open, 0.25));
  EXPECT_EQ(coordinator.ReservedWidth(1160, 200), open);
  EXPECT_EQ(coordinator.ReservedWidth(900, 200), 100);
  EXPECT_EQ(coordinator.ReservedWidth(1000, 900), 100);
  EXPECT_TRUE(coordinator.SetDockProgress(open, 1.0));
  EXPECT_EQ(coordinator.ReservedWidth(900, 200),
            LeftLoomCoordinator::kFoldedWidth);
}

TEST(LeftLoomCoordinatorTest, OneBudgetServesLayoutPinAndDock) {
  LeftLoomCoordinator coordinator;
  coordinator.SetTabsEnabled(true, /*tabs_prefer_collapsed=*/false);
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);
  constexpr int kFoldedTabs = 56;
  const int minimum = coordinator.MinDockableWidth(kFoldedTabs);
  // 800 px page + folded Loom + folded tabs + one gap beside each.
  EXPECT_EQ(minimum, LeftLoomCoordinator::kPreferredPageWidth +
                         LeftLoomCoordinator::kFoldedWidth + kFoldedTabs +
                         2 * LeftLoomCoordinator::kCompanionRailGap);
  EXPECT_FALSE(coordinator.CanDockAnything(minimum - 1, kFoldedTabs));
  EXPECT_TRUE(coordinator.CanDockAnything(minimum, kFoldedTabs));
  // The layout's tab-strip cap is the same arithmetic as the minimum: with the
  // folded tabs it returns exactly the folded width.
  EXPECT_EQ(coordinator.MaxTabsWidthForPage(minimum), kFoldedTabs);
  EXPECT_EQ(coordinator.MaxTabsWidthForPage(minimum + 100), kFoldedTabs + 100);
  // The Loom resize handle reads the symmetric page budget: at the dock
  // threshold it fits the folded rail, and it grows with the spare room.
  EXPECT_EQ(coordinator.MaxLoomWidthForPage(minimum, kFoldedTabs), kFoldedTabs);
  EXPECT_EQ(coordinator.MaxLoomWidthForPage(minimum + 100, kFoldedTabs),
            kFoldedTabs + 100);
  // A pin is refused until the explicit pin width, never earlier than docking.
  constexpr int kMaxTabs = 400;
  EXPECT_GE(*coordinator.LoomPinWidthShortfall(minimum, kMaxTabs), 1);
}

TEST(RailHoverDwellTest, NativeDwellAndInsideEdgeDelay) {
  RailHoverDwell dwell;
  const base::TimeTicks start = base::TimeTicks() + base::Seconds(1);
  EXPECT_FALSE(dwell.Sample(30, false, start));
  EXPECT_FALSE(dwell.Sample(30, false, start + base::Milliseconds(40)));
  EXPECT_FALSE(dwell.Sample(50, false, start + base::Milliseconds(51)));
  EXPECT_FALSE(dwell.Sample(32, true, start + base::Milliseconds(200)));
  EXPECT_TRUE(dwell.Sample(32, true, start + base::Milliseconds(201)));

  dwell.Reset();
  EXPECT_FALSE(dwell.Sample(32, false, start));
  EXPECT_FALSE(dwell.Sample(32, false, start + base::Milliseconds(60)));
  EXPECT_TRUE(dwell.Sample(32, false, start + base::Milliseconds(70)));
}

}  // namespace
}  // namespace magican
