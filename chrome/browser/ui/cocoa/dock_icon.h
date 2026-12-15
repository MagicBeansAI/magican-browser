// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_COCOA_DOCK_ICON_H_
#define CHROME_BROWSER_UI_COCOA_DOCK_ICON_H_

#import <Cocoa/Cocoa.h>

#include "base/time/time.h"

// A class representing the dock icon of the Chromium app. It's its own class
// since several parts of the app want to manipulate the display of the dock
// icon.
//
// Like all UI, it must only be messaged from the UI thread.
@interface DockIcon : NSObject

@property (class, strong, readonly) DockIcon* sharedDockIcon;

// Updates the icon. Use the setters below to set the details first.
- (void)updateIcon;

// Download progress ///////////////////////////////////////////////////////////

// Indicates how many downloads are in progress.
- (void)setDownloads:(int)downloads;

// Indicates whether the progress indicator should be in an indeterminate state
// or not.
- (void)setIndeterminate:(BOOL)indeterminate;

// Indicates the amount of progress made of the download. Ranges from [0..1].
- (void)setProgress:(float)progress;

// Starts one 1.2 s orb and line cycle for a Dock bounce our own code
// requested as an attention moment (a run needs you while Magican is not
// frontmost). The star and the tile stay still. A retrigger while the
// cycle runs restarts its window. Stops after the cycle, when the app
// becomes active or hidden, at the safety cap, or when reduced motion turns
// on; the resting icon then stays.
- (void)noteAttentionBounce;

// Starts one launch-only Dock tile cycle. It is idempotent for the lifetime
// of this DockIcon instance and is skipped when reduced motion is enabled.
- (void)noteLaunchBounce;

// Stops the inner motion as soon as the waiting state clears.
- (void)cancelAttentionBounce;

@end

#endif  // CHROME_BROWSER_UI_COCOA_DOCK_ICON_H_
