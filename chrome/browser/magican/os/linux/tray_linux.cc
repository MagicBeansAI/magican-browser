// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/tray_linux.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/task/thread_pool.h"

namespace magican::os {

OsAvailability TrayAvailabilityFor(BusNameState watcher) {
  return watcher == BusNameState::kOwned ? OsAvailability::kSupported
                                         : OsAvailability::kUnsupported;
}

LinuxTray::LinuxTray() = default;
LinuxTray::~LinuxTray() = default;

OsAvailability LinuxTray::Availability() const {
  return available_ ? OsAvailability::kSupported
                    : OsAvailability::kUnsupported;
}

void LinuxTray::Probe(base::OnceClosure done) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE,
       base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce([] { return ProbeBusName(kStatusNotifierWatcherName); }),
      base::BindOnce(&LinuxTray::OnProbed, weak_factory_.GetWeakPtr(),
                     std::move(done)));
}

void LinuxTray::OnProbed(base::OnceClosure done, BusNameState watcher) {
  available_ = TrayAvailabilityFor(watcher) == OsAvailability::kSupported;
  if (done) {
    std::move(done).Run();
  }
}

}  // namespace magican::os
