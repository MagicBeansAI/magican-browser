// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/notifications_linux.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::os {
namespace {

TEST(MagicanLinuxNotificationsTest, PendingApprovalsText) {
  EXPECT_EQ(PendingApprovalsText(1), u"1 approval is waiting");
  EXPECT_EQ(PendingApprovalsText(2), u"2 approvals are waiting");
  EXPECT_EQ(PendingApprovalsText(999), u"999 approvals are waiting");
  EXPECT_EQ(PendingApprovalsText(1000), u"999+ approvals are waiting");
  EXPECT_EQ(PendingApprovalsText(4000000000u), u"999+ approvals are waiting");
}

}  // namespace
}  // namespace magican::os
