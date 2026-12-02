// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WHEEL_FAKE_WHEEL_STATE_PROVIDER_H_
#define CHROME_BROWSER_MAGICAN_WHEEL_FAKE_WHEEL_STATE_PROVIDER_H_

#include <map>
#include <optional>

#include "chrome/browser/magican/wheel/wheel_state.h"

namespace magican::wheel {

class FakeWheelStateProvider : public WheelStateProvider {
 public:
  FakeWheelStateProvider();
  ~FakeWheelStateProvider() override;

  base::CallbackListSubscription WatchWheel(automation::TabKey tab,
                                            WheelChanged callback) override;
  void Publish(automation::TabKey tab, std::optional<WheelDriver> driver);

  // Tests can advance the authoritative snapshot before delivering its update.
  void SetSnapshot(automation::TabKey tab, std::optional<WheelDriver> driver);
  void Notify(automation::TabKey tab);

 private:
  struct Entry {
    WheelSnapshot snapshot;
    base::RepeatingCallbackList<void(WheelSnapshot)> changed;
  };
  std::map<automation::TabKey, Entry> entries_;
};

}  // namespace magican::wheel

#endif  // CHROME_BROWSER_MAGICAN_WHEEL_FAKE_WHEEL_STATE_PROVIDER_H_
