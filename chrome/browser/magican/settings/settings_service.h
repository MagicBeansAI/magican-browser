// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_SERVICE_H_

#include "base/files/file_path.h"

namespace magican::settings {

base::FilePath SettingsConfigPath();

// Listens on the settings socket on macOS and Linux. Not gated on
// --magican-native-automation: that switch owns browser.sock only. A missing
// home does not crash; the socket is simply not opened. Does not bind
// :3017 or :3018 and does not write run/host-gateway.owner.
void MaybeStartSettingsBridge();

}  // namespace magican::settings

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_SERVICE_H_
