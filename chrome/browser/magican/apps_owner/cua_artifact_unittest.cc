// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/cua_artifact.h"

#include <array>
#include <string>
#include <string_view>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

TEST(CuaArtifactTest, BoundTranscriptMatchesDesktopV3) {
  using namespace std::literals;
  constexpr auto kExecutable = "CuaDriver.app/Contents/MacOS/cua-driver"sv;
  const std::string stamp(1537, 'x');
  const std::array<internal::CuaArtifactFixtureEntry, 6> entries = {{
      {"CuaDriver.app", 0040700, {}},
      {"CuaDriver.app/Contents", 0040700, {}},
      {"CuaDriver.app/Contents/MacOS", 0040700, {}},
      {kExecutable, 0100500,
       "\x7f"
       "Cua\0"sv},
      {"CuaDriver.app/Contents/Resources", 0040700, {}},
      {"CuaDriver.app/Contents/Resources/stamp.bin", 0100400, stamp},
  }};
  EXPECT_EQ(
      "blake3:b6ad3d38974d5bf4413042c8d8b5cb3d29de091614ec9bfb346d83c7e20d371f",
      internal::BoundCuaArtifactDigestForTesting(
          "/private/var/fixture/CuaDriver.app/Contents/MacOS/cua-driver",
          kExecutable,
          {0xffffffff8d0000f0, 0x0000000200000007, 0100500, 501, 20}, entries));
}

}  // namespace
}  // namespace magican::apps_owner
