// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/theme/magican_frame_palette.h"

#include <set>
#include <tuple>

#include "base/strings/string_util.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "third_party/skia/include/core/SkColor.h"

namespace magican::theme {
namespace {

bool ExpectDark(std::string_view id) {
  if (base::EndsWith(id, "-dark", base::CompareCase::SENSITIVE)) {
    return true;
  }
  if (base::EndsWith(id, "-light", base::CompareCase::SENSITIVE)) {
    return false;
  }
  return id == "arcane-terminal" || id == "retro-16bit" || id == "jarvis";
}

TEST(MagicanFramePalette, BakedTableHasTwentyFourDistinctRows) {
  const auto rows = AllFramePalettes();
  EXPECT_EQ(rows.size(), 24u);
  std::set<std::string_view> ids;
  std::set<std::tuple<SkColor, SkColor, SkColor, SkColor>> colors;
  for (const FramePalette& row : rows) {
    EXPECT_TRUE(ids.insert(row.id).second) << row.id;
    EXPECT_TRUE(colors
                    .insert(std::make_tuple(row.frame, row.surface, row.text,
                                            row.accent))
                    .second)
        << row.id;
    EXPECT_EQ(SkColorGetA(row.frame), SK_AlphaOPAQUE) << row.id;
    EXPECT_EQ(SkColorGetA(row.surface), SK_AlphaOPAQUE) << row.id;
    EXPECT_EQ(SkColorGetA(row.text), SK_AlphaOPAQUE) << row.id;
    EXPECT_EQ(SkColorGetA(row.accent), SK_AlphaOPAQUE) << row.id;
    EXPECT_EQ(row.mode == FrameMode::kDark, ExpectDark(row.id)) << row.id;
    EXPECT_EQ(FindFramePalette(row.id), &row);
  }
  EXPECT_EQ(ids.size(), 24u);
  EXPECT_EQ(colors.size(), 24u);
}

TEST(MagicanFramePalette, RejectsUnknownAndRetiredIds) {
  EXPECT_EQ(FindFramePalette("bubbly"), nullptr);
  EXPECT_EQ(FindFramePalette("soft-machine"), nullptr);
  EXPECT_EQ(FindFramePalette("sorbet-light"), nullptr);
  EXPECT_EQ(FindFramePalette("Sorbet"), nullptr);
  EXPECT_EQ(FindFramePalette(""), nullptr);
  EXPECT_EQ(FindFramePalette("sorbet "), nullptr);
}

TEST(MagicanFramePalette, DefaultSorbetIsLight) {
  const FramePalette* sorbet = FindFramePalette(kDefaultThemeId);
  ASSERT_TRUE(sorbet);
  EXPECT_EQ(sorbet->id, "sorbet");
  EXPECT_EQ(sorbet->mode, FrameMode::kLight);
}

TEST(MagicanFramePalette, SharedBlackFrameStillDiffers) {
  const FramePalette* mario = FindFramePalette("mario-8bit-dark");
  const FramePalette* mono = FindFramePalette("mono-dark");
  ASSERT_TRUE(mario);
  ASSERT_TRUE(mono);
  EXPECT_EQ(mario->frame, SkColorSetRGB(0x00, 0x00, 0x00));
  EXPECT_EQ(mono->frame, mario->frame);
  EXPECT_EQ(mario->mode, FrameMode::kDark);
  EXPECT_EQ(mono->mode, FrameMode::kDark);
  EXPECT_NE(std::make_tuple(mario->surface, mario->text, mario->accent),
            std::make_tuple(mono->surface, mono->text, mono->accent));
}

}  // namespace
}  // namespace magican::theme
