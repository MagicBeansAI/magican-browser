// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_WINDOW_CAPTURE_MAC_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_WINDOW_CAPTURE_MAC_H_

#include "chrome/browser/magican/os/capture.h"

namespace magican::helpers {

// This adapter captures with the signed accessory's own Screen Recording grant.
const os::Capture& HelperCapture();

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_WINDOW_CAPTURE_MAC_H_
