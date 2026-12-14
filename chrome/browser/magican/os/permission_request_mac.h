// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_PERMISSION_REQUEST_MAC_H_
#define CHROME_BROWSER_MAGICAN_OS_PERMISSION_REQUEST_MAC_H_

#include <memory>

#include "chrome/browser/magican/os/permission_request.h"

// Permission requests on macOS: the browser process's own prompts, built
// into //chrome/browser/magican/os:permission_request, so only its admitted
// callers (setup, credential, the microphone request) reach it. The signed
// helper keeps its own adapter for the grants it holds
// (helpers/microphone_request_mac.mm): the process holding the grant owns
// the adapter (os/README.md).
//
//   kMicrophone       +[AVCaptureDevice requestAccessForMediaType:
//                     AVMediaTypeAudio completionHandler:]: the macOS
//                     prompt names this process. The completion handler
//                     replies on the caller's sequence.
//   kAccessibility    AXIsProcessTrustedWithOptions with
//                     kAXTrustedCheckOptionPrompt: the prompt offers System
//                     Settings; the reply reads the trust in force when the
//                     call returns, like a cancelled quiet read.
//   kScreenRecording  CGRequestScreenCaptureAccess: same prompt contract.
//   kInputMonitoring  CGRequestListenEventAccess: same prompt contract.
//   Anything else     kUnsupported. Full Disk Access, Speech Recognition
//                     and Messages Automation keep their caller routes
//                     (setup's System Settings rows, the helper's speech
//                     lease, setup's Messages probe).
//
namespace magican::os {

// The kinds the macOS factory prompts for in this process. The factory
// forwards other kinds to their existing caller routes.
bool MacPermissionRequestHandles(PermissionKind kind);

// Call Request on a sequenced context. The reply runs on that sequence.
std::unique_ptr<PermissionRequest> CreateMacPermissionRequest();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_PERMISSION_REQUEST_MAC_H_
