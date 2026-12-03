// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_INPUT_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_INPUT_LINUX_H_

#include "chrome/browser/magican/os/input.h"

// Listen-only input monitoring on the Linux desktop (P7-linux L6,
// plans/work/out/design-C1impl-p7-linux.md §1).
//
// X11: XInput2 >= 2.0 is the grant; the probe selects raw key events on the
// root window and clears the selection at once. Wayland: kUnsupported, since
// the protocol forbids system-wide monitoring; push-to-talk uses the
// GlobalShortcuts portal, which is shell state, not this interface.
//
// Like the seam, this adapter never synthesizes input. Synthesis (XTest, or
// libei through the RemoteDesktop portal) is CuaDriver's concern.
namespace magican::os {

// Every read blocks on the X server: call on a MayBlock worker.
const Input& LinuxInput();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_INPUT_LINUX_H_
