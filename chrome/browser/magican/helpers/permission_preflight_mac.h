// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_PERMISSION_PREFLIGHT_MAC_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_PERMISSION_PREFLIGHT_MAC_H_

#include "base/values.h"
#include "chrome/browser/magican/os/permission_status.h"

namespace magican::helpers {

// Non-prompting reads in the desktop accessory. The browser has its own
// grants. Speech recognition is read by the separate Swift child.
const os::PermissionStatus& HelperPermissions();
bool HasMicrophoneGrant();
bool HasScreenRecordingGrant();
const char* PermissionWord(os::PermissionGrant grant);
base::DictValue ReadNativePermissionStatus();

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_PERMISSION_PREFLIGHT_MAC_H_
