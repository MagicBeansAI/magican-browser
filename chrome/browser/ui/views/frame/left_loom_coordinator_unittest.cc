// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/left_loom_coordinator.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican {
namespace {

using Dock = LeftLoomCoordinator::Dock;

TEST(LeftLoomCoordinatorTest, OpeningEitherDockFoldsTheOther) {
  LeftLoomCoordinator coordinator;
  coordinator.SetTabsEnabled(true, /*tabs_prefer_collapsed=*/false);
  coordinator.SetLoomAvailable(true, /*tabs_prefer_collapsed=*/false);
  EXPECT_EQ(coordinator.dock(), Dock::kTabs);

  coordinator.RequestLoomExpansion(true);
  EXPECT_EQ(coordinator.dock(), Dock::kLoom);
  EXPECT_TRUE(coordinator.ShouldFoldTabs());

  coordinator.RequestTabsCollapse(false);
  EXPECT_EQ(coordinator.dock(), Dock::kTabs);
  EXPECT_FALSE(coordinator.ShouldFoldTabs());

  coordinator.RequestTabsCollapse(true);
  EXPECT_EQ(coordinator.dock(), Dock::kNone);
  EXPECT_TRUE(coordinator.ShouldFoldTabs());

  coordinator.RequestLoomExpansion(true);
  coordinator.RequestLoomExpansion(false);
  EXPECT_EQ(coordinator.dock(), Dock::kNone);
  EXPECT_TRUE(coordinator.ShouldFoldTabs());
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

  EXPECT_EQ(coordinator.ReservedWidth(1024, 200), 262);
  coordinator.SetPreferredWidth(540);
  EXPECT_EQ(coordinator.ReservedWidth(1024, 200), 360);
  EXPECT_EQ(coordinator.ReservedWidth(880, 200), 240);
  EXPECT_EQ(coordinator.ReservedWidth(859, 200), 58);
  EXPECT_EQ(coordinator.ReservedWidth(257, 200), 0);
  EXPECT_EQ(coordinator.dock(), Dock::kLoom);
  EXPECT_EQ(coordinator.ReservedWidth(1024, 200), 360);

  coordinator.SetPreferredWidth(100);
  EXPECT_EQ(coordinator.ReservedWidth(1024, 200), 220);
}

}  // namespace
}  // namespace magican
