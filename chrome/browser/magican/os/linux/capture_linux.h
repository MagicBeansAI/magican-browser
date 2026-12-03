// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_CAPTURE_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_CAPTURE_LINUX_H_

#include "chrome/browser/magican/os/capture.h"

// Screen capture on the Linux desktop, in-process (P7-linux L7,
// plans/work/out/design-C1impl-p7-linux.md §1). Linux has no universal
// capture command, so ScreenCommand stays kUnsupported and the host calls
// CaptureScreen instead.
namespace magican::os {

// X11 session: one frame from webrtc's ScreenCapturerX11, the 1-based
// display picked from its RandR monitor list, cropped to the region and
// encoded as PNG.
//
// CaptureScreen may be called on any sequence. The capture runs on a
// dedicated thread of its own, and `reply` runs on that thread, so the
// caller must hand the result back itself. One capture runs at a time; a
// second concurrent call replies kBusy.
//
// FrontmostWindowOwner reads _NET_ACTIVE_WINDOW and _NET_WM_PID on X11 and
// blocks on the X server; on Wayland no client can see which window is in
// front, so it is kUnsupported. CaptureFrontWindow is kUnsupported on both:
// its only caller, the HUD, is the deferred P7b-surfaces work.
const Capture& LinuxCapture();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_CAPTURE_LINUX_H_
