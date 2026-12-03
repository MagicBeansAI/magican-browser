// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/power/power_holds.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::power {
namespace {

// Desktop's keepawake: prevent_sleep is display(true).idle(true), and the orb
// is display(false).idle(true).
TEST(MagicanPowerHoldsTest, HoldsMatchDesktopAssertions) {
  EXPECT_EQ(device::mojom::WakeLockType::kPreventDisplaySleep,
            WakeLockTypeFor(PowerHold::kPreventSleep));
  EXPECT_EQ(device::mojom::WakeLockType::kPreventAppSuspension,
            WakeLockTypeFor(PowerHold::kVoiceSession));
}

}  // namespace
}  // namespace magican::power
