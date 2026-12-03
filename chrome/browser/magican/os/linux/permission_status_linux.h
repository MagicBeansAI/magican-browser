// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_PERMISSION_STATUS_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_PERMISSION_STATUS_LINUX_H_

#include "chrome/browser/magican/os/permission_status.h"

// The browser's quiet permission reads on the Linux desktop (P7-linux L6,
// plans/work/out/design-C1impl-p7-linux.md §1). Built only with use_dbus.
//
//   kAccessibility     AccessibilityControl::ReadTrust (AT-SPI IsEnabled).
//   kMicrophone        kGranted when the PipeWire or PulseAudio socket
//                      accepts a connection, else kUnknown. Linux has no
//                      per-app microphone gate.
//   kScreenRecording   X11: kGranted once the display opens. Wayland:
//                      kGranted while a ScreenCast restore token is held,
//                      else kUnknown.
//   kInputMonitoring   Input::ReadMonitoring.
//   kFullDiskAccess, kSpeechRecognition, kMessagesAutomation
//                      kUnsupported: Linux has no such capability.
//
// No read prompts, activates a D-Bus service or opens a portal. Every read
// may block on the session bus, the X server or a socket: call on a
// MayBlock worker, never on the UI or IO thread.
namespace magican::os {

const PermissionStatus& LinuxPermissionStatus();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_PERMISSION_STATUS_LINUX_H_
