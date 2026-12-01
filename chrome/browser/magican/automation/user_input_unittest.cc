// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/user_input.h"

#include "testing/gtest/include/gtest/gtest.h"

// SD7.
namespace magican::automation {
namespace {

constexpr base::TimeDelta kWindow = base::Seconds(5);

base::TimeTicks Start() {
  return base::TimeTicks() + base::Seconds(100);
}

TEST(MagicanUserInputTest, TheUsersRecentClickMakesTheOpenTheirs) {
  const TabInteraction click{/*from_debugger=*/false, Start()};
  EXPECT_TRUE(OpenedByUser(click, Start(), kWindow));
  EXPECT_TRUE(OpenedByUser(click, Start() + base::Seconds(5), kWindow));
}

TEST(MagicanUserInputTest, TheLanesInjectedClickDoesNot) {
  const TabInteraction click{/*from_debugger=*/true, Start()};
  EXPECT_FALSE(OpenedByUser(click, Start(), kWindow));
}

TEST(MagicanUserInputTest, AnOldOrMissingGestureDoesNot) {
  const TabInteraction click{/*from_debugger=*/false, Start()};
  EXPECT_FALSE(OpenedByUser(click, Start() + base::Seconds(6), kWindow));
  EXPECT_FALSE(OpenedByUser(std::nullopt, Start(), kWindow));
  // A clock that went backwards proves nothing.
  EXPECT_FALSE(OpenedByUser(click, Start() - base::Seconds(1), kWindow));
}

}  // namespace
}  // namespace magican::automation
