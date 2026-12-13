// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_UI_CUA_DRIVER_SETUP_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_UI_CUA_DRIVER_SETUP_H_

#include <cstdint>
#include <optional>
#include <string>

#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/startup/startup_custody.h"

namespace magican::settings_ui {

// macOS versions with per-app control grants separate from Accessibility.
bool ControlPolicyHasSeparateAppGrants();

struct CuaDriverPermissions {
  bool accessibility;
  bool screen_recording;
};

// The packaged loopback login has profile-scoped custody. Legacy HTTPS
// sessions keep their separate Keychain admission.
bool IsPackagedCuaDriverEngine(const GURL& engine);

struct PackagedCuaDriverSession {
  uint64_t route_revision;
  startup::CustodySession custody;

  bool Matches(const PackagedCuaDriverSession& current) const;
};

std::optional<PackagedCuaDriverSession> ReadPackagedCuaDriverSession(
    const startup::CustodyOwner& owner,
    const startup::CustodyTicket& ticket,
    const GURL& selected_engine,
    base::FunctionRef<std::optional<edge::SelectedEngineRoute>()> read_route =
        &edge::ReadSelectedSettingsEngineRoute,
    base::FunctionRef<
        base::expected<startup::CustodySession, startup::CustodyResult>(
            const startup::CustodyOwner&,
            const GURL&)> read_custody = &startup::ReadCustody);

// Blocking. The caller verifies the selected engine session and owns the
// transient native Settings gesture. Check the session again at mutation.
base::expected<void, std::string> InstallPinnedCuaDriver(
    base::FunctionRef<bool()> session_current);

base::expected<CuaDriverPermissions, std::string> CheckCuaDriverPermissions(
    bool request_grant,
    base::FunctionRef<bool()> session_current);

// Read signed driver status under profile custody and the desktop I/O lease.
// Restart is limited to a verified pinned daemon and proves its replacement.
base::expected<CuaDriverPermissions, std::string>
CheckPackagedCuaDriverPermissions(const startup::CustodyOwner& owner,
                                  const startup::CustodyTicket& ticket,
                                  bool restart);

}  // namespace magican::settings_ui

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_UI_CUA_DRIVER_SETUP_H_
