// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_TRAY_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_TRAY_LINUX_H_

#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/magican/os/linux/bus_name_linux.h"
#include "chrome/browser/magican/os/tray.h"

// The Linux Tray (P7-linux L11, plans/work/out/design-C1impl-p7-linux.md §1).
// The icon itself stays with Chromium's status tray: on Linux that is
// StatusIconLinuxDbus, a StatusNotifierItem. This reports only whether a
// StatusNotifierWatcher is there to show it. GNOME without the AppIndicator
// extension has none; the .desktop actions and the notification then keep
// Open App reachable.
namespace magican::os {

// The StatusNotifier watcher's well-known name on the session bus.
inline constexpr char kStatusNotifierWatcherName[] =
    "org.kde.StatusNotifierWatcher";

// Pure, unit-tested: only a running watcher can show an item. An activatable
// one is not enough, because Chromium's item does not start it.
OsAvailability TrayAvailabilityFor(BusNameState watcher);

// Availability() answers from the last Probe(); until the first one finishes
// it is kUnsupported, so a caller that needs the truth waits for Probe's
// reply. UI sequence only.
class LinuxTray final : public Tray {
 public:
  LinuxTray();
  LinuxTray(const LinuxTray&) = delete;
  LinuxTray& operator=(const LinuxTray&) = delete;
  ~LinuxTray() override;

  OsAvailability Availability() const override;

  // Asks the session bus on a worker, then runs `done` on the calling
  // sequence. Dropped if this object is gone by then.
  void Probe(base::OnceClosure done);

 private:
  void OnProbed(base::OnceClosure done, BusNameState watcher);

  bool available_ = false;
  base::WeakPtrFactory<LinuxTray> weak_factory_{this};
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_TRAY_LINUX_H_
