// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/a11y_bus_linux.h"

#include <memory>
#include <utility>

#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "chrome/browser/magican/os/linux/permission_rules_linux.h"
#include "chrome/browser/magican/os/linux/private_bus_linux.h"
#include "dbus/message.h"
#include "dbus/object_path.h"

namespace magican::os {

namespace {

constexpr char kDBusName[] = "org.freedesktop.DBus";
constexpr char kDBusPath[] = "/org/freedesktop/DBus";
constexpr char kDBusInterface[] = "org.freedesktop.DBus";
constexpr char kPropertiesInterface[] = "org.freedesktop.DBus.Properties";
constexpr base::TimeDelta kCallTimeout = base::Seconds(3);

std::optional<bool> ReadIsEnabled(PrivateSessionBus& bus) {
  auto call = std::make_unique<dbus::MethodCall>(kPropertiesInterface, "Get");
  dbus::MessageWriter writer(call.get());
  writer.AppendString(kA11yStatusInterface);
  writer.AppendString(kA11yEnabledProperty);
  BusCallOutcome outcome =
      bus.Call(kA11yBusName, dbus::ObjectPath(kA11yBusPath), std::move(call),
               kCallTimeout);
  if (!outcome.response) {
    return std::nullopt;
  }
  dbus::MessageReader reader(outcome.response.get());
  bool enabled = false;
  if (!reader.PopVariantOfBool(&enabled)) {
    return std::nullopt;
  }
  return enabled;
}

}  // namespace

std::optional<bool> SessionNameHasOwner(PrivateSessionBus& bus,
                                        const std::string& name) {
  auto call =
      std::make_unique<dbus::MethodCall>(kDBusInterface, "NameHasOwner");
  dbus::MessageWriter writer(call.get());
  writer.AppendString(name);
  BusCallOutcome outcome = bus.Call(kDBusName, dbus::ObjectPath(kDBusPath),
                                    std::move(call), kCallTimeout);
  if (!outcome.response) {
    return std::nullopt;
  }
  dbus::MessageReader reader(outcome.response.get());
  bool owned = false;
  if (!reader.PopBool(&owned)) {
    return std::nullopt;
  }
  return owned;
}

OsResult<PermissionGrant> ReadA11yTrust() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  std::unique_ptr<PrivateSessionBus> bus = PrivateSessionBus::Connect();
  if (!bus) {
    return A11yGrantFor(/*bus_owned=*/false, std::nullopt);
  }
  // Check ownership first: a Get on an unowned well-known name would ask the
  // bus to activate at-spi-bus-launcher, which a quiet read must not do.
  const std::optional<bool> owned = SessionNameHasOwner(*bus, kA11yBusName);
  if (!owned || !*owned) {
    return A11yGrantFor(/*bus_owned=*/false, std::nullopt);
  }
  return A11yGrantFor(/*bus_owned=*/true, ReadIsEnabled(*bus));
}

}  // namespace magican::os
