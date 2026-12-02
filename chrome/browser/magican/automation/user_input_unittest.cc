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
  TabInteraction record;
  RecordInteraction(record, /*activating=*/true, InputSource::kUser, Start());
  EXPECT_TRUE(OpenedByUser(record, Start(), kWindow));
  EXPECT_TRUE(OpenedByUser(record, Start() + base::Seconds(5), kWindow));
}

TEST(MagicanUserInputTest, TheLanesInjectedClickDoesNot) {
  TabInteraction record;
  EXPECT_FALSE(
      RecordInteraction(record, true, InputSource::kDebugger, Start()));
  EXPECT_FALSE(OpenedByUser(record, Start(), kWindow));
}

TEST(MagicanUserInputTest, NativeMagicanActivationDoesNotCountAsUserInput) {
  TabInteraction record;
  EXPECT_FALSE(
      RecordInteraction(record, true, InputSource::kNativeMagican, Start()));
  EXPECT_FALSE(OpenedByUser(record, Start(), kWindow));
  EXPECT_TRUE(RecordInteraction(record, true, InputSource::kUser, Start()));
  EXPECT_FALSE(RecordInteraction(record, true, InputSource::kNativeMagican,
                                 Start() + base::Seconds(1)));
  EXPECT_EQ(record.last_user_input, Start());
}

// Self round 1, I-1: a scroll start is not a gesture, and the browser builds
// it without the debugger marker.
TEST(MagicanUserInputTest, ScrollsDoNotCount) {
  TabInteraction record;
  RecordInteraction(record, /*activating=*/false, InputSource::kUser, Start());
  EXPECT_FALSE(OpenedByUser(record, Start(), kWindow));
}

// Self round 1, I-2: the lane's input inside the user's gesture does not
// take the user's page.
TEST(MagicanUserInputTest, InjectedInputDoesNotEraseTheUsers) {
  TabInteraction record;
  RecordInteraction(record, true, InputSource::kUser, Start());
  RecordInteraction(record, true, InputSource::kDebugger,
                    Start() + base::Seconds(1));
  EXPECT_TRUE(OpenedByUser(record, Start() + base::Seconds(2), kWindow));
}

TEST(MagicanUserInputTest, AnOldOrMissingGestureDoesNot) {
  TabInteraction record;
  EXPECT_FALSE(OpenedByUser(record, Start(), kWindow));
  RecordInteraction(record, true, InputSource::kUser, Start());
  EXPECT_FALSE(OpenedByUser(record, Start() + base::Seconds(6), kWindow));
  // A clock that went backwards proves nothing.
  EXPECT_FALSE(OpenedByUser(record, Start() - base::Seconds(1), kWindow));
}

}  // namespace
}  // namespace magican::automation
