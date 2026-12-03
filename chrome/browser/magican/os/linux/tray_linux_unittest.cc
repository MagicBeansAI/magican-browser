// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/tray_linux.h"

#include <optional>

#include "chrome/browser/magican/os/linux/bus_name_linux.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::os {
namespace {

TEST(MagicanLinuxBusNameTest, ClassifiesTheBusAnswers) {
  EXPECT_EQ(ClassifyBusName(true, false), BusNameState::kOwned);
  EXPECT_EQ(ClassifyBusName(true, true), BusNameState::kOwned);
  EXPECT_EQ(ClassifyBusName(false, true), BusNameState::kActivatable);
  EXPECT_EQ(ClassifyBusName(false, false), BusNameState::kAbsent);
  EXPECT_EQ(ClassifyBusName(std::nullopt, false), BusNameState::kNoBus);
  EXPECT_EQ(ClassifyBusName(std::nullopt, true), BusNameState::kNoBus);
}

TEST(MagicanLinuxTrayTest, OnlyARunningWatcherCanShowTheItem) {
  EXPECT_EQ(TrayAvailabilityFor(BusNameState::kOwned),
            OsAvailability::kSupported);
  EXPECT_EQ(TrayAvailabilityFor(BusNameState::kActivatable),
            OsAvailability::kUnsupported);
  EXPECT_EQ(TrayAvailabilityFor(BusNameState::kAbsent),
            OsAvailability::kUnsupported);
  EXPECT_EQ(TrayAvailabilityFor(BusNameState::kNoBus),
            OsAvailability::kUnsupported);
}

TEST(MagicanLinuxTrayTest, WatcherPresenceFollowsTheNewOwner) {
  EXPECT_TRUE(WatcherPresentForOwner(":1.42"));
  EXPECT_FALSE(WatcherPresentForOwner(""));
}

TEST(MagicanLinuxTrayTest, UnprobedTrayIsUnsupported) {
  EXPECT_EQ(LinuxTray().Availability(), OsAvailability::kUnsupported);
}

}  // namespace
}  // namespace magican::os
