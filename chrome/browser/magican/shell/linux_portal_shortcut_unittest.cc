// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/linux_portal_shortcut.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::shell {
namespace {

TEST(LinuxPortalShortcutTest, ImplicitPanelChordIsNotSuggestedToDesktop) {
  EXPECT_EQ(ChooseLinuxPortalShortcut(false, true),
            LinuxPortalShortcut::kDesktopChooses);
  EXPECT_EQ(ChooseLinuxPortalShortcut(false, false),
            LinuxPortalShortcut::kDesktopChooses);
}

TEST(LinuxPortalShortcutTest, ExplicitOverrideRequiresAnAcceptedChord) {
  EXPECT_EQ(ChooseLinuxPortalShortcut(true, true),
            LinuxPortalShortcut::kExplicitTrigger);
  EXPECT_EQ(ChooseLinuxPortalShortcut(true, false),
            LinuxPortalShortcut::kUnavailable);
}

}  // namespace
}  // namespace magican::shell
