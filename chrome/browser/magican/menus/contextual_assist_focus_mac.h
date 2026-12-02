// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_CONTEXTUAL_ASSIST_FOCUS_MAC_H_
#define CHROME_BROWSER_MAGICAN_MENUS_CONTEXTUAL_ASSIST_FOCUS_MAC_H_

#include "base/functional/callback_helpers.h"
#include "ui/gfx/native_ui_types.h"

namespace magican::menus {

// These functions run on the browser UI sequence. A window hosted in another
// process may have no local NSWindow. In that case focus cannot be established.
bool HasMacCaptureFocus(gfx::NativeWindow window);
bool HasMacCaptureContinuity(gfx::NativeWindow window);
base::ScopedClosureRunner ObserveMacCaptureContinuityLoss(
    gfx::NativeWindow window,
    base::RepeatingClosure on_loss);
base::ScopedClosureRunner ObserveMacCaptureFocusLoss(
    gfx::NativeWindow window,
    base::RepeatingClosure on_inactive);

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_CONTEXTUAL_ASSIST_FOCUS_MAC_H_
