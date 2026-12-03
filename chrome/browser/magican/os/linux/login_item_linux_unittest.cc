// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/login_item_linux.h"

#include <string>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::os {
namespace {

TEST(MagicanLinuxLoginItemTest, PlainEntryIsOn) {
  EXPECT_TRUE(AutostartEntryEnabled("[Desktop Entry]\n"
                                    "Type=Application\n"
                                    "Terminal=false\n"
                                    "Exec=magican-browser\n"
                                    "Name=Magican\n"));
}

TEST(MagicanLinuxLoginItemTest, NoEntryGroupIsOff) {
  EXPECT_FALSE(AutostartEntryEnabled(""));
  EXPECT_FALSE(AutostartEntryEnabled("Exec=magican-browser\n"));
  EXPECT_FALSE(AutostartEntryEnabled("[Desktop Action x]\nExec=a\n"));
}

TEST(MagicanLinuxLoginItemTest, HiddenTrueIsOff) {
  EXPECT_FALSE(AutostartEntryEnabled("[Desktop Entry]\nHidden=true\n"));
  EXPECT_FALSE(AutostartEntryEnabled("[Desktop Entry]\nHidden = TRUE\n"));
  EXPECT_TRUE(AutostartEntryEnabled("[Desktop Entry]\nHidden=false\n"));
}

TEST(MagicanLinuxLoginItemTest, GnomeDisabledIsOff) {
  EXPECT_FALSE(AutostartEntryEnabled(
      "[Desktop Entry]\nX-GNOME-Autostart-enabled=false\n"));
  EXPECT_TRUE(AutostartEntryEnabled(
      "[Desktop Entry]\nX-GNOME-Autostart-enabled=true\n"));
}

TEST(MagicanLinuxLoginItemTest, OnlyTheDesktopEntryGroupCounts) {
  // A flag in another group does not switch the entry off.
  EXPECT_TRUE(AutostartEntryEnabled("[Desktop Entry]\nName=Magican\n"
                                    "[Desktop Action x]\nHidden=true\n"));
  // And a flag in the entry still does when other groups follow.
  EXPECT_FALSE(AutostartEntryEnabled("[Desktop Entry]\nHidden=true\n"
                                     "[Desktop Action x]\nName=x\n"));
}

TEST(MagicanLinuxLoginItemTest, CommentsAndCarriageReturnsAreTolerated) {
  EXPECT_TRUE(AutostartEntryEnabled("# a comment\r\n[Desktop Entry]\r\n"
                                    "# Hidden=true\r\nName=Magican\r\n"));
  EXPECT_FALSE(AutostartEntryEnabled("[Desktop Entry]\r\nHidden=true\r\n"));
}

}  // namespace
}  // namespace magican::os
