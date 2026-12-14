// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#import "chrome/browser/magican/helpers/surface_panel_mac.h"

#import <QuartzCore/QuartzCore.h>

#include "testing/gtest/include/gtest/gtest.h"
#include "ui/base/test/scoped_fake_nswindow_focus.h"

namespace magican::helpers {
namespace {

TEST(SurfacePanelMacTest, CompletionNotchRoundsOnlyItsLowerCorners) {
  [NSApplication sharedApplication];
  MagicanSurfacePanel* panel = [MagicanSurfacePanel
      nonactivatingPanelWithContentRect:NSMakeRect(0, 0, 200, 34)];
  [panel configureNotchCompletionShape];
  EXPECT_FALSE(panel.opaque);
  EXPECT_FALSE(panel.canBecomeKeyWindow);
  EXPECT_TRUE(panel.contentView.wantsLayer);
  EXPECT_TRUE(panel.contentView.layer.masksToBounds);
  EXPECT_EQ(17.0, panel.contentView.layer.cornerRadius);
  EXPECT_EQ(kCALayerMinXMinYCorner | kCALayerMaxXMinYCorner,
            panel.contentView.layer.maskedCorners);
  [panel close];
}

TEST(SurfacePanelMacTest, ExpandingAssistLeavesTheSourceWindowKey) {
  [NSApplication sharedApplication];
  ui::test::ScopedFakeNSWindowFocus focus;
  NSWindow* source =
      [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 80, 60)
                                  styleMask:NSWindowStyleMaskTitled
                                    backing:NSBackingStoreBuffered
                                      defer:NO];
  source.releasedWhenClosed = NO;
  [source makeKeyWindow];
  ASSERT_EQ(source, NSApp.keyWindow);

  MagicanSurfacePanel* assist = [MagicanSurfacePanel
      nonactivatingPanelWithContentRect:NSMakeRect(24, 24, 96, 40)];
  EXPECT_TRUE(assist.styleMask & NSWindowStyleMaskNonactivatingPanel);
  EXPECT_TRUE(assist.becomesKeyOnlyIfNeeded);
  EXPECT_FALSE(assist.canBecomeKeyWindow);

  // A fresh presentation also clears any previous text-input admission.
  assist.admitsKey = YES;
  [assist resizeAssistToFrame:NSMakeRect(24, 24, 456, 520)];
  EXPECT_EQ(456, NSWidth(assist.frame));
  EXPECT_EQ(520, NSHeight(assist.frame));
  EXPECT_FALSE(assist.canBecomeKeyWindow);
  EXPECT_FALSE(assist.isKeyWindow);
  EXPECT_EQ(source, NSApp.keyWindow);

  [assist close];
  [source orderOut:nil];
  [source close];
}

TEST(SurfacePanelMacTest, DrawKeyboardExitReturnsKeyAndStaysVisible) {
  [NSApplication sharedApplication];
  ui::test::ScopedFakeNSWindowFocus focus;
  MagicanSurfacePanel* draw = [MagicanSurfacePanel
      nonactivatingPanelWithContentRect:NSMakeRect(0, 0, 320, 240)];
  [draw orderFrontRegardless];

  // A click on the Test me answer field lends the panel keys.
  draw.admitsKey = YES;
  [draw makeKeyWindow];
  ASSERT_TRUE(draw.isKeyWindow);

  // Tab or Shift+Tab off the card sends editing false. The helper returns
  // keys and the Draw layer stays on screen.
  [draw releaseKeyboardFocusKeepingVisible:YES];
  EXPECT_FALSE(draw.admitsKey);
  EXPECT_FALSE(draw.canBecomeKeyWindow);
  EXPECT_FALSE(draw.isKeyWindow);
  EXPECT_NE(draw, NSApp.keyWindow);
  EXPECT_TRUE(draw.visible);

  // Only another click on the field asks again, so nothing admits keys now.
  [draw makeKeyWindow];
  EXPECT_FALSE(draw.isKeyWindow);

  [draw orderOut:nil];
  [draw close];
}

}  // namespace
}  // namespace magican::helpers
