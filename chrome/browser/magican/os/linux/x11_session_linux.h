// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_X11_SESSION_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_X11_SESSION_LINUX_H_

#include <optional>

#include "base/process/process_handle.h"

// Short X11 probes for the Linux adapters (P7-linux L6). Each opens its own
// connection to the display named by --x11-display or $DISPLAY, and closes
// it before returning, so it never touches the browser's own X connection
// or its thread. Each blocks on the X server: call on a MayBlock worker.
//
// Built from x11_session_linux.cc with ozone_platform_x11, else from
// x11_session_stub_linux.cc, where no display ever opens.
namespace magican::os {

// True when the display accepts a connection.
bool X11DisplayOpens();

// nullopt when the display does not open, else whether XInput2 >= 2.0
// answered.
std::optional<bool> X11HasXInput2();

// Listen-only monitoring probe. Selects raw key presses on the root window
// for all master devices, then clears that selection, so nothing stays
// installed. nullopt when the display does not open, else whether both
// requests succeeded.
std::optional<bool> X11ProbeRawKeyEvents();

// _NET_WM_PID of the root window's _NET_ACTIVE_WINDOW. nullopt without a
// display, an EWMH window manager, an active window or a PID property.
std::optional<base::ProcessId> X11ActiveWindowPid();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_X11_SESSION_LINUX_H_
