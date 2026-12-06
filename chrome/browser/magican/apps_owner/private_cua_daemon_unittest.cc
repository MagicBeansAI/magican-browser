// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/private_cua_daemon.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

TEST(PrivateCuaDaemonTest, OnlyReapingTheOwnedChildConfirmsExit) {
  using internal::ClassifyCuaChildWait;
  using internal::CuaChildState;
  constexpr base::ProcessId kChild = 123;

  EXPECT_EQ(CuaChildState::kUncertain, ClassifyCuaChildWait(kChild, -1, 0));
  EXPECT_EQ(CuaChildState::kRunning, ClassifyCuaChildWait(kChild, 0, 0));
  EXPECT_EQ(CuaChildState::kUncertain,
            ClassifyCuaChildWait(kChild, kChild + 1, 0));
  EXPECT_EQ(CuaChildState::kExited, ClassifyCuaChildWait(kChild, kChild, 0));
}

}  // namespace
}  // namespace magican::apps_owner
