// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/screenshot_portal_linux.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::os {
namespace {

TEST(MagicanLinuxScreenshotPortalTest, RequestPathFollowsThePortalSpec) {
  EXPECT_EQ("/org/freedesktop/portal/desktop/request/1_42/magican7",
            PortalRequestPath(":1.42", "magican7"));
  EXPECT_EQ("/org/freedesktop/portal/desktop/request/1_2_3/t_1",
            PortalRequestPath(":1.2.3", "t_1"));
}

TEST(MagicanLinuxScreenshotPortalTest, RequestPathRefusesOtherShapes) {
  // A well-known name, an empty sender, and characters an object path
  // element cannot hold.
  EXPECT_EQ("", PortalRequestPath("org.example.App", "magican7"));
  EXPECT_EQ("", PortalRequestPath(":", "magican7"));
  EXPECT_EQ("", PortalRequestPath(":1-2", "magican7"));
  EXPECT_EQ("", PortalRequestPath(":1.42", ""));
  EXPECT_EQ("", PortalRequestPath(":1.42", "a/b"));
  EXPECT_EQ("", PortalRequestPath(":1.42", "a.b"));
}

}  // namespace
}  // namespace magican::os
