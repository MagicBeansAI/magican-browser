// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_TRAY_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_TRAY_LINUX_H_

#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/threading/sequence_bound.h"
#include "chrome/browser/magican/os/linux/bus_name_linux.h"
#include "chrome/browser/magican/os/tray.h"

// The Linux Tray (P7-linux L11, plans/work/out/design-C1impl-p7-linux.md §1).
// The icon itself stays with Chromium's status tray: on Linux that is
// StatusIconLinuxDbus, a StatusNotifierItem. This reports only whether a
// StatusNotifierWatcher is there to show it, and keeps reporting as the
// desktop's tray host comes and goes (NameOwnerChanged). GNOME without the
// AppIndicator extension has none; the .desktop actions and the notification
// then keep Open App reachable.
namespace magican::os {

// The StatusNotifier watcher's well-known name on the session bus.
inline constexpr char kStatusNotifierWatcherName[] =
    "org.kde.StatusNotifierWatcher";

// Pure, unit-tested: only a running watcher can show an item. An activatable
// one is not enough, because Chromium's item does not start it.
OsAvailability TrayAvailabilityFor(BusNameState watcher);

// Pure, unit-tested: whether a NameOwnerChanged signal's new owner means the
// watcher is present. The empty string is "no owner".
bool WatcherPresentForOwner(const std::string& new_owner);

// Availability() answers from the last report; until the first one arrives
// it is kUnsupported. UI sequence only.
class LinuxTray final : public Tray {
 public:
  // `available` is true while a watcher owns its name. Runs on the UI
  // sequence for the first state and for each change.
  using WatchCallback = base::RepeatingCallback<void(bool available)>;

  LinuxTray();
  LinuxTray(const LinuxTray&) = delete;
  LinuxTray& operator=(const LinuxTray&) = delete;
  ~LinuxTray() override;

  OsAvailability Availability() const override;

  // Starts watching, once. The connection lives on its own worker, is closed
  // when this object goes, and reports nothing after that.
  void Watch(WatchCallback on_change);

 private:
  class Watcher;

  enum class StateSource { kInitialQuery, kBusEvent };

  void OnWatcherState(StateSource source, bool available);

  bool received_bus_event_ = false;
  bool available_ = false;
  WatchCallback on_change_;
  base::SequenceBound<Watcher> watcher_;
  base::WeakPtrFactory<LinuxTray> weak_factory_{this};
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_TRAY_LINUX_H_
