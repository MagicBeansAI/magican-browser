// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/screencast_token_linux.h"

#include <string>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::os {
namespace {

TEST(MagicanLinuxScreenCastTokenTest, OnlyPortalShapedTokensArePlausible) {
  EXPECT_TRUE(IsPlausibleRestoreToken("4c9fa8f2-7d6e-4b8a-9a43-0d2f1e6b5c71"));
  EXPECT_TRUE(IsPlausibleRestoreToken(std::string(512, 'a')));
  EXPECT_FALSE(IsPlausibleRestoreToken(""));
  EXPECT_FALSE(IsPlausibleRestoreToken(std::string(513, 'a')));
  EXPECT_FALSE(IsPlausibleRestoreToken("with space"));
  EXPECT_FALSE(IsPlausibleRestoreToken("line\nbreak"));
  EXPECT_FALSE(IsPlausibleRestoreToken(std::string("nul\0byte", 8)));
}

}  // namespace
}  // namespace magican::os
