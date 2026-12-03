// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_PERMISSION_REQUEST_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_PERMISSION_REQUEST_LINUX_H_

#include <memory>

#include "chrome/browser/magican/os/permission_request.h"

// Permission requests on the Linux desktop (P7-linux L8,
// plans/work/out/design-C1impl-p7-linux.md §1). Built into
// //chrome/browser/magican/os:permission_request, so only its admitted
// callers (setup, credential, the microphone request) reach it.
//
//   kAccessibility    Sets org.a11y.Status.IsEnabled=true on org.a11y.Bus,
//                     the session-wide toggle screen readers set, then
//                     reads it back. C1: setup calls this only on an
//                     explicit user click, with text saying it enables
//                     accessibility for the whole desktop session.
//   kScreenRecording  Wayland: a ScreenCast portal session with
//                     persist_mode=2; the picker shows once and the restore
//                     token is kept. X11: the status, with no prompt.
//   kMicrophone       Linux has no prompt: the status.
//   Anything else     kUnsupported.
//
// Call Request on a sequenced context. The reply runs on that sequence.
namespace magican::os {

std::unique_ptr<PermissionRequest> CreateLinuxPermissionRequest();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_PERMISSION_REQUEST_LINUX_H_
