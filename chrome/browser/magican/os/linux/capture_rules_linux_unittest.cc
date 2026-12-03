// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/capture_rules_linux.h"

#include <limits>
#include <optional>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::os {
namespace {

TEST(MagicanLinuxCaptureRulesTest, ParsesTheRouteRegion) {
  EXPECT_EQ((PixelRect{10, -20, 300, 400}),
            ParseCaptureRegion(" 10, -20 ,300,400 "));
  EXPECT_FALSE(ParseCaptureRegion(""));
  EXPECT_FALSE(ParseCaptureRegion("1,2,3"));
  EXPECT_FALSE(ParseCaptureRegion("1,2,3,4,5"));
  EXPECT_FALSE(ParseCaptureRegion("1,2,0,4"));
  EXPECT_FALSE(ParseCaptureRegion("1,2,3,-4"));
  EXPECT_FALSE(ParseCaptureRegion("a,2,3,4"));
}

TEST(MagicanLinuxCaptureRulesTest, NoRegionIsTheWholeFrame) {
  EXPECT_EQ((PixelRect{0, 0, 1920, 1080}),
            CropForRegion(1920, 0, 1920, 1080, std::nullopt));
  EXPECT_FALSE(CropForRegion(0, 0, 0, 1080, std::nullopt));
}

TEST(MagicanLinuxCaptureRulesTest, RegionIsClippedInFramePixels) {
  // A second monitor at x=1920: the region is in desktop coordinates.
  EXPECT_EQ((PixelRect{80, 10, 100, 50}),
            CropForRegion(1920, 0, 1920, 1080, PixelRect{2000, 10, 100, 50}));
  // Partly off the frame on both sides.
  EXPECT_EQ((PixelRect{0, 0, 20, 30}),
            CropForRegion(0, 0, 20, 30, PixelRect{-5, -5, 100, 100}));
  // Entirely off the frame.
  EXPECT_FALSE(CropForRegion(1920, 0, 1920, 1080, PixelRect{0, 0, 1920, 1080}));
  // x + w beyond int.
  constexpr int kMax = std::numeric_limits<int>::max();
  EXPECT_EQ((PixelRect{10, 0, 90, 10}),
            CropForRegion(0, 0, 100, 10, PixelRect{10, 0, kMax, kMax}));
}

TEST(MagicanLinuxCaptureRulesTest, DisplaysAreOneBased) {
  EXPECT_EQ(0u, DisplaySourceIndex(1, 2));
  EXPECT_EQ(1u, DisplaySourceIndex(2, 2));
  EXPECT_FALSE(DisplaySourceIndex(0, 2));
  EXPECT_FALSE(DisplaySourceIndex(3, 2));
  EXPECT_FALSE(DisplaySourceIndex(-1, 2));
  EXPECT_FALSE(DisplaySourceIndex(1, 0));
}

}  // namespace
}  // namespace magican::os
