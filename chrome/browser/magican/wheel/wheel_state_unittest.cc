// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_state.h"

#include <map>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/test/scoped_feature_list.h"
#include "chrome/common/magican_features.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::wheel {
namespace {

class FakeWheelStateProvider : public WheelStateProvider {
 public:
  base::CallbackListSubscription WatchWheel(automation::TabKey tab,
                                            WheelChanged callback) override {
    auto& entry = entries_[tab];
    auto subscription = entry.changed.Add(callback);
    callback.Run(entry.snapshot);
    return subscription;
  }

  void Publish(automation::TabKey tab, std::optional<WheelDriver> driver) {
    auto& entry = entries_[tab];
    entry.snapshot = {driver, entry.snapshot.revision + 1};
    entry.changed.Notify(entry.snapshot);
  }

 private:
  struct Entry {
    WheelSnapshot snapshot;
    base::RepeatingCallbackList<void(WheelSnapshot)> changed;
  };
  std::map<automation::TabKey, Entry> entries_;
};

class WheelStateTest : public testing::Test {
 protected:
  void TearDown() override { SetWheelStateProvider(nullptr); }
  base::test::ScopedFeatureList feature_;
  FakeWheelStateProvider provider_;
};

TEST_F(WheelStateTest, PerTabInitialStateTransitionsAndProviderTeardown) {
  feature_.InitAndEnableFeature(chrome::features::kMagicanPhase3);
  std::vector<WheelSnapshot> updates;
  WheelStateObservation observation(
      1, base::BindRepeating(
             [](std::vector<WheelSnapshot>* updates, WheelSnapshot snapshot) {
               updates->push_back(snapshot);
             },
             &updates));
  provider_.Publish(1, WheelDriver::kMagican);
  SetWheelStateProvider(&provider_);
  provider_.Publish(2, WheelDriver::kYou);
  provider_.Publish(1, WheelDriver::kNeedsYou);
  provider_.Publish(1, std::nullopt);
  provider_.Publish(1, WheelDriver::kYou);
  EXPECT_EQ(ReadWheelState(1), (WheelSnapshot{WheelDriver::kYou, 4}));
  EXPECT_EQ(ReadWheelState(2), (WheelSnapshot{WheelDriver::kYou, 1}));
  SetWheelStateProvider(nullptr);
  provider_.Publish(1, WheelDriver::kMagican);
  EXPECT_EQ(updates, (std::vector<WheelSnapshot>{{},
                                                 {WheelDriver::kMagican, 1},
                                                 {WheelDriver::kNeedsYou, 2},
                                                 {std::nullopt, 3},
                                                 {WheelDriver::kYou, 4},
                                                 {}}));
}

TEST_F(WheelStateTest, PhaseGateHidesProvider) {
  feature_.InitAndDisableFeature(chrome::features::kMagicanPhase3);
  SetWheelStateProvider(&provider_);
  bool updated = false;
  WheelStateObservation observation(
      1, base::BindRepeating(
             [](bool* updated, WheelSnapshot) { *updated = true; }, &updated));
  provider_.Publish(1, WheelDriver::kNeedsYou);
  EXPECT_EQ(ReadWheelState(1), WheelSnapshot{});
  EXPECT_FALSE(updated);
}

}  // namespace
}  // namespace magican::wheel
