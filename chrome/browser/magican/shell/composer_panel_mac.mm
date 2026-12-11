// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/composer_panel_mac.h"

#import <Cocoa/Cocoa.h>

#include "ui/views/widget/widget.h"

namespace magican::shell {

void SetComposerPanelIgnoresMouse(views::Widget& widget, bool ignore) {
  NSWindow* window = widget.GetNativeWindow().GetNativeNSWindow();
  if (window && !window.attachedSheet && !NSEvent.pressedMouseButtons &&
      window.ignoresMouseEvents != ignore) {
    window.ignoresMouseEvents = ignore;
  }
}

bool ComposerPanelPrefersReducedMotion() {
  return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
}

bool ComposerPanelPrimaryButtonDown() {
  return NSEvent.pressedMouseButtons & 1;
}

}  // namespace magican::shell
