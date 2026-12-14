// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_SURFACE_PANEL_MAC_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_SURFACE_PANEL_MAC_H_

#import <AppKit/AppKit.h>

@interface MagicanSurfacePanel : NSPanel
@property(nonatomic) BOOL admitsKey;

+ (instancetype)nonactivatingPanelWithContentRect:(NSRect)contentRect;
- (void)releaseKeyboardFocusKeepingVisible:(BOOL)visible;
// Both the chip expansion and the host-driven open use passive placement.
- (void)resizeAssistToFrame:(NSRect)frame;
// Completion notch: square top, rounded lower corners, still nonactivating.
- (void)configureNotchCompletionShape;
@end

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_SURFACE_PANEL_MAC_H_
