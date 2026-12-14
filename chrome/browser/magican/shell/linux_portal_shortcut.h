// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_LINUX_PORTAL_SHORTCUT_H_
#define CHROME_BROWSER_MAGICAN_SHELL_LINUX_PORTAL_SHORTCUT_H_

namespace magican::shell {

enum class LinuxPortalShortcut {
  kUnavailable,
  kDesktopChooses,
  kExplicitTrigger,
};

// The direct backend can have a fallback chord. The portal only receives a
// preferred trigger from a valid explicit launch override.
inline constexpr LinuxPortalShortcut ChooseLinuxPortalShortcut(
    bool has_override,
    bool has_chord) {
  if (!has_override) {
    return LinuxPortalShortcut::kDesktopChooses;
  }
  return has_chord ? LinuxPortalShortcut::kExplicitTrigger
                   : LinuxPortalShortcut::kUnavailable;
}

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_LINUX_PORTAL_SHORTCUT_H_
