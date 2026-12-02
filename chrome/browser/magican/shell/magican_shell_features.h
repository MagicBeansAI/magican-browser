// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_SHELL_FEATURES_H_
#define CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_SHELL_FEATURES_H_

#include "base/feature_list.h"

namespace magican::shell {

// Magican: the menu-bar item and its quick box (Quick Automate). Off by
// default; turn on with --enable-features=MagicanMenuBarItem. Separate from
// --magican-native-automation, which gates the automation path only.
BASE_DECLARE_FEATURE(kMagicanMenuBarItem);

// Optional global chord that toggles the quick box, in extension-command
// syntax (for example "Command+Shift+Space"). No hotkey is registered when it
// is absent: Desktop keeps the double-Option gesture until P2-helpers.
inline constexpr char kQuickHotkeySwitch[] = "magican-quick-hotkey";

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_SHELL_FEATURES_H_
