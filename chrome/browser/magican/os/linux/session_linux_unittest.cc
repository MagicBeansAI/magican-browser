// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/session_linux.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::os {
namespace {

TEST(MagicanLinuxSessionTest, OnlyX11AndWaylandAreDisplaySessions) {
  EXPECT_EQ(DisplaySession::kX11,
            DisplaySessionFor(base::nix::SessionType::kX11));
  EXPECT_EQ(DisplaySession::kWayland,
            DisplaySessionFor(base::nix::SessionType::kWayland));
  for (base::nix::SessionType other :
       {base::nix::SessionType::kUnset, base::nix::SessionType::kOther,
        base::nix::SessionType::kUnspecified, base::nix::SessionType::kTty,
        base::nix::SessionType::kMir}) {
    EXPECT_EQ(DisplaySession::kOther, DisplaySessionFor(other));
  }
}

}  // namespace
}  // namespace magican::os
