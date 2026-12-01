// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_native_platform.h"

#include <string>
#include <vector>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::edge {
namespace {

TEST(EdgeNativePlatformTest, FiltersInventoryToCallableOperations) {
  EXPECT_EQ((std::vector<std::string>{"click", "get_window_state"}),
            ParseEdgeCuaInventory("CuaDriver tools\n"
                                  " get_window_state : Get a fresh snapshot\n"
                                  "click: Authorized interaction\n"
                                  "click: duplicate\n"
                                  "-h: switch\n"
                                  "unsafe/path: not one operation\n"
                                  "status: lifecycle\n"
                                  "MixedCase: not an Edge operation\n"));
}

}  // namespace
}  // namespace magican::edge
