// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/shortcut_suspension.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::helpers {
namespace {

TEST(ShortcutSuspensionTest, AnotherDocumentCannotClearTheHolder) {
  ShortcutSuspensions suspensions;
  const ShortcutDocumentId first{3, 10};
  const ShortcutDocumentId second{3, 11};
  EXPECT_TRUE(suspensions.Hold(first));
  EXPECT_TRUE(suspensions.suspended());
  EXPECT_FALSE(suspensions.Hold(second));
  EXPECT_TRUE(suspensions.suspended());

  EXPECT_FALSE(suspensions.Release(second));
  EXPECT_TRUE(suspensions.suspended());
  EXPECT_FALSE(suspensions.Release(ShortcutDocumentId{9, 10}));
  EXPECT_TRUE(suspensions.suspended());

  EXPECT_TRUE(suspensions.Release(first));
  EXPECT_FALSE(suspensions.suspended());
  EXPECT_FALSE(suspensions.Release(first));
}

TEST(ShortcutSuspensionTest, TeardownOfOneDocumentLeavesTheOtherSuspended) {
  ShortcutSuspensions suspensions;
  const ShortcutDocumentId first{3, 10};
  const ShortcutDocumentId second{4, 10};
  EXPECT_TRUE(suspensions.Hold(first));
  EXPECT_FALSE(suspensions.Hold(second));
  EXPECT_FALSE(suspensions.Release(first));
  EXPECT_TRUE(suspensions.suspended());
  EXPECT_TRUE(suspensions.Release(second));
  EXPECT_FALSE(suspensions.suspended());
}

TEST(ShortcutSuspensionTest, ReplacementStillSeesTheHeldSuspension) {
  ShortcutSuspensions suspensions;
  const ShortcutDocumentId document{4, 8};
  EXPECT_TRUE(suspensions.Hold(document));
  EXPECT_TRUE(suspensions.suspended());
  EXPECT_FALSE(suspensions.Hold(document));
  EXPECT_TRUE(suspensions.suspended());
  EXPECT_FALSE(suspensions.Hold(ShortcutDocumentId{}));
  EXPECT_TRUE(suspensions.Release(document));
  EXPECT_FALSE(suspensions.suspended());
}

}  // namespace
}  // namespace magican::helpers
