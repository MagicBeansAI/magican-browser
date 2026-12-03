// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_BUS_NAME_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_BUS_NAME_LINUX_H_

#include <optional>
#include <string_view>

// Whether a well-known name on the user's session bus has a service behind it
// (P7-linux L11: the StatusNotifierWatcher behind the tray, and the Secret
// Service behind setup's credential row). Linux with use_dbus only.
namespace magican::os {

enum class BusNameState {
  // A service owns the name now.
  kOwned,
  // Nobody owns it, but the bus can start a service for it on demand.
  kActivatable,
  // Nobody owns it and nothing can be started for it.
  kAbsent,
  // There is no session bus, or it did not answer: the state is not known.
  kNoBus,
};

// Pure mapping from the two bus answers. `owned` is nullopt when
// NameHasOwner got no answer, and then so is the rest.
BusNameState ClassifyBusName(std::optional<bool> owned, bool activatable);

// Asks the bus. Blocks: call it on a MayBlock worker that allows base sync
// primitives, never on the UI thread. It opens its own private connection and
// closes it again. Never logs the name's owner.
BusNameState ProbeBusName(std::string_view name);

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_BUS_NAME_LINUX_H_
