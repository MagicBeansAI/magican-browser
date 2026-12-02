// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/fake_wheel_state_provider.h"

namespace magican::wheel {

FakeWheelStateProvider::FakeWheelStateProvider() = default;

FakeWheelStateProvider::~FakeWheelStateProvider() = default;

base::CallbackListSubscription FakeWheelStateProvider::WatchWheel(
    automation::TabKey tab,
    WheelChanged callback) {
  auto& entry = entries_[tab];
  auto subscription = entry.changed.Add(callback);
  callback.Run(entry.snapshot);
  return subscription;
}

void FakeWheelStateProvider::Publish(automation::TabKey tab,
                                     std::optional<WheelDriver> driver) {
  SetSnapshot(tab, driver);
  Notify(tab);
}

void FakeWheelStateProvider::SetSnapshot(automation::TabKey tab,
                                         std::optional<WheelDriver> driver) {
  auto& snapshot = entries_[tab].snapshot;
  snapshot = {driver, snapshot.revision + 1};
}

void FakeWheelStateProvider::Notify(automation::TabKey tab) {
  auto& entry = entries_.at(tab);
  entry.changed.Notify(entry.snapshot);
}

}  // namespace magican::wheel
