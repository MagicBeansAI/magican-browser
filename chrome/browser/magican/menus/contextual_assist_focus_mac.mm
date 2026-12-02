// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#import "chrome/browser/magican/menus/contextual_assist_focus_mac.h"

#import <AppKit/AppKit.h>

#include "base/functional/bind.h"

namespace magican::menus {

bool HasMacCaptureFocus(gfx::NativeWindow window) {
  NSWindow* native = window.GetNativeNSWindow();
  return native && NSApp.active && NSApp.keyWindow == native &&
         native.isKeyWindow;
}

base::ScopedClosureRunner ObserveMacCaptureFocusLoss(
    gfx::NativeWindow window,
    base::RepeatingClosure on_inactive) {
  NSWindow* native = window.GetNativeNSWindow();
  if (!native) {
    return {};
  }
  NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
  void (^on_loss)(NSNotification*) = ^(NSNotification*) {
    on_inactive.Run();
  };
  id key_observer = [center addObserverForName:NSWindowDidResignKeyNotification
                                        object:native
                                         queue:nil
                                    usingBlock:on_loss];
  id app_observer =
      [center addObserverForName:NSApplicationDidResignActiveNotification
                          object:NSApp
                           queue:nil
                      usingBlock:on_loss];
  return base::ScopedClosureRunner(base::BindOnce(
      [](id key, id app) {
        NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
        [center removeObserver:key];
        [center removeObserver:app];
      },
      key_observer, app_observer));
}

}  // namespace magican::menus
