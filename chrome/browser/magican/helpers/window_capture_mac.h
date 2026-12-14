// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_WINDOW_CAPTURE_MAC_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_WINDOW_CAPTURE_MAC_H_

#include <CoreGraphics/CoreGraphics.h>

#include "base/functional/callback.h"
#include "chrome/browser/magican/os/capture.h"

namespace magican::helpers {

// This adapter captures with the signed accessory's own Screen Recording grant.
const os::Capture& HelperCapture();

// Availability of the macOS display capture API, independent of the TCC grant.
bool HelperDisplayCaptureSupported();
// The display and crop are pinned in the native surface. The source rectangle
// uses display-local points with a top-left origin.
void CaptureHelperDisplay(CGDirectDisplayID display,
                          CGRect display_bounds,
                          CGRect source,
                          double scale,
                          os::Capture::WindowReply reply,
                          base::RepeatingCallback<bool()> may_capture = {});

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_WINDOW_CAPTURE_MAC_H_
