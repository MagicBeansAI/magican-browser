// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#import "chrome/browser/magican/menus/contextual_assist_focus_mac.h"

#import <AppKit/AppKit.h>

#include "base/apple/scoped_objc_class_swizzler.h"
#include "base/functional/bind.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "ui/base/test/scoped_fake_nswindow_focus.h"

@interface ContextualAssistInactiveApplicationDonor : NSObject
- (BOOL)isActive;
@end

@implementation ContextualAssistInactiveApplicationDonor
- (BOOL)isActive {
  return NO;
}
@end

namespace magican::menus {
namespace {

NSWindow* CreateCaptureTestWindow() {
  NSWindow* window =
      [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 80, 60)
                                  styleMask:NSWindowStyleMaskTitled
                                    backing:NSBackingStoreBuffered
                                      defer:NO];
  window.releasedWhenClosed = NO;
  return window;
}

TEST(ContextualAssistFocusMacTest, RefusesLastKeyWindowWhenAppIsInactive) {
  [NSApplication sharedApplication];
  ui::test::ScopedFakeNSWindowFocus focus;
  NSWindow* window = CreateCaptureTestWindow();
  [window makeKeyWindow];
  EXPECT_EQ(window, NSApp.keyWindow);
  EXPECT_TRUE(window.isKeyWindow);
  base::apple::ScopedObjCClassSwizzler inactive(
      [NSApplication class], [ContextualAssistInactiveApplicationDonor class],
      @selector(isActive));
  EXPECT_FALSE(HasMacCaptureFocus(gfx::NativeWindow(window)));
  [window orderOut:nil];
  [window close];
}

TEST(ContextualAssistFocusMacTest, ObservesKeyWindowAndApplicationLoss) {
  [NSApplication sharedApplication];
  ui::test::ScopedFakeNSWindowFocus focus;
  NSWindow* source = CreateCaptureTestWindow();
  NSWindow* other = CreateCaptureTestWindow();
  [source makeKeyWindow];

  int losses = 0;
  auto subscription = ObserveMacCaptureFocusLoss(
      gfx::NativeWindow(source),
      base::BindRepeating([](int* count) { ++(*count); }, &losses));
  [other makeKeyWindow];
  EXPECT_EQ(1, losses);

  [source makeKeyWindow];
  [NSNotificationCenter.defaultCenter
      postNotificationName:NSApplicationDidResignActiveNotification
                    object:NSApp];
  EXPECT_EQ(2, losses);

  subscription.RunAndReset();
  [source orderOut:nil];
  [source close];
  [other close];
  EXPECT_EQ(2, losses);
}

TEST(ContextualAssistFocusMacTest, CaptureContinuityRejectsOtherKeyWindow) {
  [NSApplication sharedApplication];
  ui::test::ScopedFakeNSWindowFocus focus;
  NSWindow* source = CreateCaptureTestWindow();
  NSWindow* other = CreateCaptureTestWindow();
  [source makeKeyWindow];

  int losses = 0;
  auto subscription = ObserveMacCaptureContinuityLoss(
      gfx::NativeWindow(source),
      base::BindRepeating([](int* count) { ++(*count); }, &losses));
  [other makeKeyWindow];
  [source makeKeyWindow];
  EXPECT_EQ(1, losses);

  [NSWorkspace.sharedWorkspace.notificationCenter
      postNotificationName:NSWorkspaceDidActivateApplicationNotification
                    object:NSWorkspace.sharedWorkspace];
  EXPECT_EQ(2, losses);

  subscription.RunAndReset();
  [source orderOut:nil];
  [source close];
  [other close];
}

}  // namespace
}  // namespace magican::menus
