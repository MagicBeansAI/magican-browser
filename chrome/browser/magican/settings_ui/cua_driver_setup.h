// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_UI_CUA_DRIVER_SETUP_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_UI_CUA_DRIVER_SETUP_H_

#include <string>

#include "base/functional/function_ref.h"
#include "base/types/expected.h"

namespace magican::settings_ui {

struct CuaDriverPermissions {
  bool accessibility;
  bool screen_recording;
};

// Blocking. The caller verifies the selected engine session and owns the
// transient native Settings gesture. Check the session again at mutation.
base::expected<void, std::string> InstallPinnedCuaDriver(
    base::FunctionRef<bool()> session_current);

base::expected<CuaDriverPermissions, std::string> CheckCuaDriverPermissions(
    bool request_grant,
    base::FunctionRef<bool()> session_current);

}  // namespace magican::settings_ui

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_UI_CUA_DRIVER_SETUP_H_
