// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_WINDOW_CAPTURE_MAC_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_WINDOW_CAPTURE_MAC_H_

#include <sys/types.h>

#include <optional>
#include <string>

#include "base/values.h"

namespace magican::helpers {

struct WindowCapture {
  base::DictValue metadata;
  std::string base64;
};

using WindowCaptureReply = void (^)(std::optional<WindowCapture>);

// Sample on the AppKit main thread before hiding or refocusing a surface.
std::optional<pid_t> FrontmostCapturableProcess();

// Called only for an explicit HUD action with Screen Recording granted.
// Captures one onscreen window of the previously frontmost process.
void CaptureFrontWindow(pid_t pid, WindowCaptureReply reply);

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_WINDOW_CAPTURE_MAC_H_
