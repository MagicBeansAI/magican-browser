// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_LOGIN_ITEM_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_LOGIN_ITEM_LINUX_H_

#include <string_view>

#include "chrome/browser/magican/os/login_item.h"

// The Linux LoginItem: an XDG autostart entry (P7-linux L11,
// plans/work/out/design-C1impl-p7-linux.md §1). Reading is here. Writing it
// is the separate LoginItemMutation target, visible only to the callers that
// admit it. Linux, not ChromeOS.
namespace magican::os {

// The entry's file name under $XDG_CONFIG_HOME/autostart.
inline constexpr char kAutostartFileName[] = "magican-browser.desktop";
// What the entry runs. The launcher script, not a path, so a moved or
// upgraded install keeps working. No window opens: the tray and the
// notification are the surface.
inline constexpr char kAutostartCommand[] =
    "magican-browser --no-startup-window";

// Pure, unit-tested. True when `contents` has a [Desktop Entry] group whose
// Hidden is not true and whose X-GNOME-Autostart-enabled is not false (how
// GNOME's session settings turn an entry off without deleting it). Other
// groups and comments are ignored.
bool AutostartEntryEnabled(std::string_view contents);

// Reads the autostart file. A missing file is `false`, not an error.
class LinuxLoginItem final : public LoginItem {
 public:
  OsAvailability Availability() const override;
  // Reads one small file: call it where blocking is allowed.
  OsResult<bool> Enabled() const override;
};

const LoginItem& BrowserLoginItem();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_LOGIN_ITEM_LINUX_H_
