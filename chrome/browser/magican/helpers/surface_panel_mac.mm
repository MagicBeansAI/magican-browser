// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#import "chrome/browser/magican/helpers/surface_panel_mac.h"

@implementation MagicanSurfacePanel
@synthesize admitsKey = _admitsKey;

+ (instancetype)nonactivatingPanelWithContentRect:(NSRect)contentRect {
  MagicanSurfacePanel* panel =
      [[self alloc] initWithContentRect:contentRect
                              styleMask:NSWindowStyleMaskBorderless |
                                        NSWindowStyleMaskNonactivatingPanel
                                backing:NSBackingStoreBuffered
                                  defer:NO];
  panel.releasedWhenClosed = NO;
  panel.becomesKeyOnlyIfNeeded = YES;
  return panel;
}

- (BOOL)canBecomeKeyWindow {
  return self.admitsKey;
}

- (BOOL)canBecomeMainWindow {
  return NO;
}

- (void)releaseKeyboardFocusKeepingVisible:(BOOL)visible {
  self.admitsKey = NO;
  if (self.isKeyWindow) {
    // Ordering out lets AppKit return keyboard focus to the previous window.
    [self orderOut:nil];
    if (visible) {
      [self orderFrontRegardless];
    }
  }
}

- (void)resizeAssistToFrame:(NSRect)frame {
  [self releaseKeyboardFocusKeepingVisible:self.visible];
  [self setFrame:frame display:YES];
}
@end
