// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <string>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/path_service.h"
#include "base/strings/stringprintf.h"
#include "chrome/browser/magican/theme/magican_driver_colors.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "third_party/skia/include/core/SkColor.h"

namespace magican::theme {
namespace {

std::string Hex(SkColor color) {
  return base::StringPrintf("'#%02x%02x%02x'", SkColorGetR(color),
                            SkColorGetG(color), SkColorGetB(color));
}

// The hue at the swatch's dim alpha (its dark_background), as the overlay's
// CSS writes it: rgb(r g b / N%).
std::string Tint(const DriverSwatch& swatch) {
  const int percent = (SkColorGetA(swatch.dark_background) * 100 + 127) / 255;
  return base::StringPrintf("rgb(%d %d %d / %d%%)", SkColorGetR(swatch.hue),
                            SkColorGetG(swatch.hue), SkColorGetB(swatch.hue),
                            percent);
}

// The page overlay (a renderer resource) can't read kColorMagicanDriver*, so
// it repeats the driver hues and their dim tints. They must stay the mixer's.
TEST(MagicanOverlayColorsTest, OverlayUsesTheDriverHues) {
  base::FilePath root;
  ASSERT_TRUE(base::PathService::Get(base::DIR_SRC_TEST_DATA_ROOT, &root));
  std::string script;
  ASSERT_TRUE(base::ReadFileToString(
      root.AppendASCII(
          "chrome/renderer/resources/magican/automation_overlay.js"),
      &script));
  EXPECT_NE(std::string::npos, script.find("agent: " + Hex(kDriverAgent.hue)));
  EXPECT_NE(std::string::npos, script.find("done: " + Hex(kDriverDone.hue)));
  // The agent halo and the done halo (Opus r2 L5).
  EXPECT_NE(std::string::npos,
            script.find("agentDim: '" + Tint(kDriverAgent) + "'"));
  EXPECT_NE(std::string::npos,
            script.find("0 0 0 4px " + Tint(kDriverDone) + ";"));
}

}  // namespace
}  // namespace magican::theme
