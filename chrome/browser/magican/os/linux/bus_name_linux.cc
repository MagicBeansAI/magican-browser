// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/bus_name_linux.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/containers/contains.h"
#include "base/time/time.h"
#include "chrome/browser/magican/os/linux/private_bus_linux.h"
#include "dbus/message.h"
#include "dbus/object_path.h"

namespace magican::os {

namespace {

constexpr char kBusService[] = "org.freedesktop.DBus";
constexpr char kBusPath[] = "/org/freedesktop/DBus";
constexpr base::TimeDelta kCallTimeout = base::Seconds(3);

}  // namespace

BusNameState ClassifyBusName(std::optional<bool> owned, bool activatable) {
  if (!owned.has_value()) {
    return BusNameState::kNoBus;
  }
  if (*owned) {
    return BusNameState::kOwned;
  }
  return activatable ? BusNameState::kActivatable : BusNameState::kAbsent;
}

BusNameState ProbeBusName(std::string_view name) {
  std::unique_ptr<PrivateSessionBus> bus = PrivateSessionBus::Connect();
  if (!bus) {
    return BusNameState::kNoBus;
  }
  const dbus::ObjectPath path(kBusPath);

  auto has_owner = std::make_unique<dbus::MethodCall>(kBusService,
                                                      "NameHasOwner");
  dbus::MessageWriter(has_owner.get()).AppendString(std::string(name));
  BusCallOutcome owner =
      bus->Call(kBusService, path, std::move(has_owner), kCallTimeout);
  std::optional<bool> owned;
  if (owner.response) {
    bool value = false;
    if (dbus::MessageReader(owner.response.get()).PopBool(&value)) {
      owned = value;
    }
  }
  if (!owned.has_value() || *owned) {
    return ClassifyBusName(owned, /*activatable=*/false);
  }

  auto list = std::make_unique<dbus::MethodCall>(kBusService,
                                                 "ListActivatableNames");
  BusCallOutcome activatable =
      bus->Call(kBusService, path, std::move(list), kCallTimeout);
  bool can_start = false;
  if (activatable.response) {
    std::vector<std::string> names;
    if (dbus::MessageReader(activatable.response.get())
            .PopArrayOfStrings(&names)) {
      can_start = base::Contains(names, std::string(name));
    }
  }
  return ClassifyBusName(owned, can_start);
}

}  // namespace magican::os
