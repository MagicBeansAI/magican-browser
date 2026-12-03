// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/tray_linux.h"

#include <memory>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/task/bind_post_task.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/magican/os/linux/private_bus_linux.h"
#include "dbus/message.h"
#include "dbus/object_path.h"

namespace magican::os {

namespace {

constexpr char kBusService[] = "org.freedesktop.DBus";
constexpr char kBusPath[] = "/org/freedesktop/DBus";
constexpr char kBusInterface[] = "org.freedesktop.DBus";
constexpr base::TimeDelta kCallTimeout = base::Seconds(3);

}  // namespace

OsAvailability TrayAvailabilityFor(BusNameState watcher) {
  return watcher == BusNameState::kOwned ? OsAvailability::kSupported
                                         : OsAvailability::kUnsupported;
}

bool WatcherPresentForOwner(const std::string& new_owner) {
  return !new_owner.empty();
}

// Lives on its own MayBlock sequence: it opens a private session bus
// (blocking), listens for the watcher's NameOwnerChanged, then reads the
// current owner. The signal is connected first, so a change between the two
// is not missed.
class LinuxTray::Watcher {
 public:
  using Report = base::RepeatingCallback<void(bool)>;

  explicit Watcher(Report report) : report_(std::move(report)) {}

  void Start() {
    bus_ = PrivateSessionBus::Connect();
    if (!bus_) {
      report_.Run(false);
      return;
    }
    const dbus::ObjectPath path(kBusPath);
    bus_->ConnectToSignal(
        kBusService, path, kBusInterface, "NameOwnerChanged",
        base::BindRepeating(
            [](Report report, dbus::Signal* signal) {
              // Runs on the bus sequence.
              dbus::MessageReader reader(signal);
              std::string name;
              std::string old_owner;
              std::string new_owner;
              if (reader.PopString(&name) && reader.PopString(&old_owner) &&
                  reader.PopString(&new_owner) &&
                  name == kStatusNotifierWatcherName) {
                report.Run(WatcherPresentForOwner(new_owner));
              }
            },
            report_));
    auto call = std::make_unique<dbus::MethodCall>(kBusInterface,
                                                   "NameHasOwner");
    dbus::MessageWriter(call.get()).AppendString(kStatusNotifierWatcherName);
    BusCallOutcome outcome =
        bus_->Call(kBusService, path, std::move(call), kCallTimeout);
    bool owned = false;
    if (outcome.response) {
      dbus::MessageReader(outcome.response.get()).PopBool(&owned);
    }
    report_.Run(owned);
  }

 private:
  const Report report_;
  std::unique_ptr<PrivateSessionBus> bus_;
};

LinuxTray::LinuxTray() = default;
LinuxTray::~LinuxTray() = default;

OsAvailability LinuxTray::Availability() const {
  return available_ ? OsAvailability::kSupported
                    : OsAvailability::kUnsupported;
}

void LinuxTray::Watch(WatchCallback on_change) {
  if (watcher_) {
    return;
  }
  on_change_ = std::move(on_change);
  // The report crosses from the bus sequence to this one, and is dropped
  // once this object is gone.
  watcher_ = base::SequenceBound<Watcher>(
      base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE,
           base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN}),
      base::BindPostTaskToCurrentDefault(base::BindRepeating(
          &LinuxTray::OnWatcherState, weak_factory_.GetWeakPtr())));
  watcher_.AsyncCall(&Watcher::Start);
}

void LinuxTray::OnWatcherState(bool available) {
  available_ = available;
  if (on_change_) {
    on_change_.Run(available);
  }
}

}  // namespace magican::os
