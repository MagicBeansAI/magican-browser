// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_SHELL_FEATURES_H_
#define CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_SHELL_FEATURES_H_

#include "base/feature_list.h"

namespace magican::shell {

// Magican: the menu-bar item and its quick box (Quick Automate). On by
// default in v1 (user, 3 Dec); it stays a kill switch:
// --disable-features=MagicanMenuBarItem. Separate from
// chrome::features::kMagicanNativeAutomation, which gates the automation path
// only.
BASE_DECLARE_FEATURE(kMagicanMenuBarItem);

// Optional global chord that toggles the quick box, in extension-command
// syntax (for example "Command+Shift+Space" on macOS, "Ctrl+Shift+Space" on
// Linux). No hotkey is registered when it is absent: Desktop keeps the
// double-Option gesture until P2-helpers. On Linux the chord works under X11;
// under Wayland it needs the GlobalShortcuts portal, and is "taken or
// unavailable" without it.
inline constexpr char kQuickHotkeySwitch[] = "magican-quick-hotkey";

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_SHELL_FEATURES_H_
