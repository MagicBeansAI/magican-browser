// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_SESSION_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_SESSION_LINUX_H_

#include "base/nix/xdg_util.h"

// The Linux desktop session the browser runs in (P7-linux L1,
// plans/work/out/design-C1impl-p7-linux.md §1). Linux only, not ChromeOS.
namespace magican::os {

// Which display protocol global capture and input must use. Decided from the
// login session, not from the Ozone platform: an X11 Ozone browser under a
// Wayland session (XWayland) sees only XWayland clients, so it is Wayland.
enum class DisplaySession {
  kX11,
  kWayland,
  // A TTY, Mir, an unset XDG_SESSION_TYPE or anything else: no global
  // display capability is claimed.
  kOther,
};

// Pure mapping, unit-tested.
DisplaySession DisplaySessionFor(base::nix::SessionType type);

// XDG_SESSION_TYPE of this process. Reads the environment on every call.
DisplaySession CurrentDisplaySession();

// True inside Flatpak or Snap. Their portal-only world is out of P7's scope
// (design §4), so adapters treat such a browser as having no session grants.
bool InAppSandbox();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_SESSION_LINUX_H_
