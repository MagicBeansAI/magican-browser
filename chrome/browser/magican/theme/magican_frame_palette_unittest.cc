// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/theme/magican_frame_palette.h"

#include <algorithm>
#include <cmath>
#include <ios>
#include <numbers>
#include <set>
#include <tuple>
#include <vector>

#include "base/strings/string_util.h"
#include "chrome/browser/magican/theme/magican_driver_colors.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/gfx/color_utils.h"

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

// The clash rule of plans/work/tools/bake_frame_palette.py, which bakes the
// table. Keep the two in step.
constexpr double kClashChroma = 0.06;
constexpr double kClashHueDegrees = 18;
// "Equals or is perceptually near" a driver colour as a whole: OKLab
// distance. 0.1 is a clearly visible difference.
constexpr double kMinDriverDistance = 0.1;

struct OkLab {
  double l;
  double a;
  double b;
};

double ToLinear(U8CPU channel) {
  const double c = channel / 255.0;
  return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

OkLab ToOkLab(SkColor color) {
  const double r = ToLinear(SkColorGetR(color));
  const double g = ToLinear(SkColorGetG(color));
  const double b = ToLinear(SkColorGetB(color));
  const double l =
      std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
  const double m =
      std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
  const double s =
      std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
  return {0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
          1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
          0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s};
}

double Chroma(const OkLab& lab) {
  return std::hypot(lab.a, lab.b);
}

double HueDegrees(const OkLab& lab) {
  const double degrees = std::atan2(lab.b, lab.a) * 180 / std::numbers::pi;
  return degrees < 0 ? degrees + 360 : degrees;
}

double HueDistance(double x, double y) {
  const double d = std::fabs(x - y);
  return std::min(d, 360 - d);
}

// Driver hues are reserved in the frame (design-language.html, theme rule 3).
// A frame colour may not equal a driver colour, sit near one, or carry a
// driver's hue at more than a neutral tint.
void ExpectNotDriverHue(std::string_view id,
                        std::string_view field,
                        SkColor color) {
  const OkLab lab = ToOkLab(color);
  for (const SkColor driver : kDriverHues) {
    const OkLab driver_lab = ToOkLab(driver);
    EXPECT_NE(color, driver) << id << " " << field;
    EXPECT_GE(std::hypot(lab.l - driver_lab.l, lab.a - driver_lab.a,
                         lab.b - driver_lab.b),
              kMinDriverDistance)
        << id << " " << field << " is near a driver colour";
    if (Chroma(lab) >= kClashChroma) {
      EXPECT_GE(HueDistance(HueDegrees(lab), HueDegrees(driver_lab)),
                kClashHueDegrees)
          << id << " " << field << " carries a driver hue; rebake the table";
    }
  }
}

TEST(MagicanFramePaletteTest, AutoResolvesBothVariantsOfEveryFamily) {
  size_t families = 0;
  for (const auto& row : AllFramePalettes()) {
    if (row.mode != FrameMode::kLight) {
      EXPECT_EQ(ResolveFramePalette(row.id, /*dark=*/false), nullptr);
      continue;
    }
    ++families;
    EXPECT_EQ(ResolveFramePalette(row.id, /*dark=*/false), &row);
    const auto* dark = ResolveFramePalette(row.id, /*dark=*/true);
    ASSERT_TRUE(dark) << row.id;
    EXPECT_EQ(dark->mode, FrameMode::kDark);
  }
  EXPECT_EQ(families * 2, AllFramePalettes().size());
  EXPECT_EQ(ResolveFramePalette("unknown", /*dark=*/true), nullptr);
}

TEST(MagicanFramePalette, BakedTableHasTwentyFourDistinctRows) {
  const auto rows = AllFramePalettes();
  EXPECT_EQ(rows.size(), 24u);
  std::set<std::string_view> ids;
  std::set<std::tuple<SkColor, SkColor, SkColor>> colors;
  for (const FramePalette& row : rows) {
    EXPECT_TRUE(ids.insert(row.id).second) << row.id;
    EXPECT_TRUE(
        colors.insert(std::make_tuple(row.frame, row.surface, row.text))
            .second)
        << row.id;
    EXPECT_EQ(SkColorGetA(row.frame), SK_AlphaOPAQUE) << row.id;
    EXPECT_EQ(SkColorGetA(row.surface), SK_AlphaOPAQUE) << row.id;
    EXPECT_EQ(SkColorGetA(row.text), SK_AlphaOPAQUE) << row.id;
    EXPECT_EQ(row.mode == FrameMode::kDark, ExpectDark(row.id)) << row.id;
    EXPECT_EQ(FindFramePalette(row.id), &row);
  }
  EXPECT_EQ(ids.size(), 24u);
  EXPECT_EQ(colors.size(), 24u);
}

TEST(MagicanFramePalette, ToolbarMarksContrastInEveryAppearance) {
  for (const FramePalette& row : AllFramePalettes()) {
    SCOPED_TRACE(row.id);
    const FrameToolbarColors colors = GetFrameToolbarColors(row);
    const SkColor active_surface =
        color_utils::GetResultingPaintColor(colors.thread_ink_drop, row.surface);
    EXPECT_GE(color_utils::GetContrastRatio(colors.thread_icon, row.surface),
              color_utils::kMinimumVisibleContrastRatio);
    EXPECT_GE(color_utils::GetContrastRatio(active_surface, row.surface), 1.25f);
    EXPECT_GE(color_utils::GetContrastRatio(colors.thread_icon, active_surface),
              color_utils::kMinimumVisibleContrastRatio);
    EXPECT_GE(color_utils::GetContrastRatio(colors.divider, row.surface),
              color_utils::kMinimumVisibleContrastRatio);
    EXPECT_GT(SkColorGetR(colors.thread_icon), SkColorGetG(colors.thread_icon));
    EXPECT_GT(SkColorGetR(colors.thread_icon), SkColorGetB(colors.thread_icon));
  }
}

TEST(MagicanFramePalette, NoFrameColourIsADriverHue) {
  for (const FramePalette& row : AllFramePalettes()) {
    ExpectNotDriverHue(row.id, "frame", row.frame);
    ExpectNotDriverHue(row.id, "surface", row.surface);
    ExpectNotDriverHue(row.id, "text", row.text);
  }
}

// The rows the audit named. Each one yielded, and kept its mode's lightness.
TEST(MagicanFramePalette, ClashingThemesYieldToNeutral) {
  const FramePalette* retro = FindFramePalette("retro-16bit");
  const FramePalette* mixtape_dark = FindFramePalette("mixtape-dark");
  const FramePalette* mario = FindFramePalette("mario-8bit");
  ASSERT_TRUE(retro);
  ASSERT_TRUE(mixtape_dark);
  ASSERT_TRUE(mario);
  // Retro's amber text and Mixtape's gold text were the frame's amber.
  EXPECT_NE(retro->text, SkColorSetRGB(0xff, 0xb0, 0x00));
  EXPECT_NE(mixtape_dark->text, SkColorSetRGB(0xe8, 0xc6, 0x6a));
  EXPECT_GT(ToOkLab(retro->text).l, 0.7);
  EXPECT_GT(ToOkLab(mixtape_dark->text).l, 0.7);
  // 8-bit's sky-blue frame sat on done-blue.
  EXPECT_NE(mario->frame, SkColorSetRGB(0x5c, 0x94, 0xfc));
  EXPECT_LT(Chroma(ToOkLab(mario->frame)), kClashChroma);
}

TEST(MagicanFramePalette, DriverHuesMatchTheDesign) {
  EXPECT_EQ(kDriverYou.hue, SkColorSetRGB(0x22, 0xc5, 0x8b));
  EXPECT_EQ(kDriverAgent.hue, SkColorSetRGB(0x8f, 0x72, 0xff));
  EXPECT_EQ(kDriverNeedsYou.hue, SkColorSetRGB(0xf5, 0xa5, 0x24));
  EXPECT_EQ(kDriverDone.hue, SkColorSetRGB(0x5a, 0xa9, 0xff));
  EXPECT_EQ(kDriverPeer.hue, SkColorSetRGB(0xff, 0x6b, 0x6b));
  EXPECT_EQ(kDriverRec.hue, SkColorSetRGB(0xff, 0x4d, 0x5e));
}

double RelativeLuminance(SkColor color) {
  return 0.2126 * ToLinear(SkColorGetR(color)) +
         0.7152 * ToLinear(SkColorGetG(color)) +
         0.0722 * ToLinear(SkColorGetB(color));
}

// WCAG 2 contrast ratio between two opaque colours.
double Contrast(SkColor x, SkColor y) {
  const double lx = RelativeLuminance(x);
  const double ly = RelativeLuminance(y);
  return (std::max(lx, ly) + 0.05) / (std::min(lx, ly) + 0.05);
}

// `top` drawn over the opaque `bottom`, per channel as Skia blends.
SkColor Over(SkColor top, SkColor bottom) {
  const double a = SkColorGetA(top) / 255.0;
  const auto mix = [a](U8CPU t, U8CPU b) {
    return static_cast<U8CPU>(t * a + b * (1 - a) + 0.5);
  };
  return SkColorSetRGB(mix(SkColorGetR(top), SkColorGetR(bottom)),
                       mix(SkColorGetG(top), SkColorGetG(bottom)),
                       mix(SkColorGetB(top), SkColorGetB(bottom)));
}

// The chip's 10px label (and its dot) must reach 4.5:1 on its fill. A
// light fill is opaque. A dark fill is translucent, so it is checked over
// every dark frame and toolbar colour a tab can sit on, and over #3c3c3c
// for a non-Magican dark frame.
TEST(MagicanFramePalette, DriverChipLabelsReachContrast) {
  constexpr double kMinContrast = 4.5;
  std::vector<SkColor> dark_tabs = {SkColorSetRGB(0x1f, 0x1f, 0x1f),
                                    SkColorSetRGB(0x3c, 0x3c, 0x3c)};
  for (const FramePalette& row : AllFramePalettes()) {
    if (row.mode == FrameMode::kDark) {
      dark_tabs.push_back(row.frame);
      dark_tabs.push_back(row.surface);
    }
  }
  for (size_t i = 0; i < kDriverSwatches.size(); ++i) {
    const DriverSwatch& swatch = kDriverSwatches[i];
    EXPECT_EQ(SkColorGetA(swatch.light_background), SK_AlphaOPAQUE) << i;
    EXPECT_GE(Contrast(swatch.light_foreground, swatch.light_background),
              kMinContrast)
        << "driver " << i << " on a light frame";
    for (const SkColor tab : dark_tabs) {
      EXPECT_GE(Contrast(swatch.dark_foreground,
                         Over(swatch.dark_background, tab)),
                kMinContrast)
          << "driver " << i << " on dark tab 0x" << std::hex << tab;
    }
  }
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
  EXPECT_NE(std::make_tuple(mario->surface, mario->text),
            std::make_tuple(mono->surface, mono->text));
}

}  // namespace
}  // namespace magican::theme
