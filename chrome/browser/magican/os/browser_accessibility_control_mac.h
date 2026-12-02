// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_BROWSER_ACCESSIBILITY_CONTROL_MAC_H_
#define CHROME_BROWSER_MAGICAN_OS_BROWSER_ACCESSIBILITY_CONTROL_MAC_H_

#include "chrome/browser/magican/os/accessibility_control.h"

namespace magican::os {

// The browser supplies the existing runner and all required admission.
const AccessibilityControl& BrowserAccessibilityControl();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_BROWSER_ACCESSIBILITY_CONTROL_MAC_H_
