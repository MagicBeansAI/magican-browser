// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_A11Y_BUS_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_A11Y_BUS_LINUX_H_

#include <optional>
#include <string>

#include "chrome/browser/magican/os/permission_status.h"

// The AT-SPI session toggle (P7-linux L6). Screen readers set
// org.a11y.Status.IsEnabled on org.a11y.Bus, and Chromium's ATK bridge
// watches the same property (ui/accessibility/platform/
// atk_util_auralinux.cc). Built only with use_dbus.
//
// Only reads live here. Writing IsEnabled is a permission request and stays
// in //chrome/browser/magican/os:permission_request (L8).
namespace magican::os {

class PrivateSessionBus;

inline constexpr char kA11yBusName[] = "org.a11y.Bus";
inline constexpr char kA11yBusPath[] = "/org/a11y/bus";
inline constexpr char kA11yStatusInterface[] = "org.a11y.Status";
inline constexpr char kA11yEnabledProperty[] = "IsEnabled";

// org.freedesktop.DBus.NameHasOwner. nullopt when the bus did not answer.
// Asking never starts (D-Bus activates) the named service.
std::optional<bool> SessionNameHasOwner(PrivateSessionBus& bus,
                                        const std::string& name);

// The quiet trust read: kUnknown without a session bus or an a11y bus owner,
// else IsEnabled as kGranted or kMissing. It never activates the a11y bus
// launcher. Blocks on a private session-bus connection: never call it on the
// UI or IO thread.
OsResult<PermissionGrant> ReadA11yTrust();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_A11Y_BUS_LINUX_H_
