// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/theme/magican_frame_palette.h"

#include <algorithm>
#include <cmath>
#include <ios>
#include <set>
#include <tuple>
#include <vector>

#include "base/strings/string_util.h"
#include "base/values.h"
#include "chrome/browser/magican/theme/magican_driver_colors.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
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
  return id == "arcane-terminal" || id == "retro-16bit" || id == "jarvis" ||
         id == "aurora";
}

TEST(MagicanFramePaletteTest, LookSharesAppearanceWithoutChangingColors) {
  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterDictionaryPref(kAppearancePref);
  EXPECT_EQ(kStandardLook, ReadLook(prefs));
  prefs.SetDict(kAppearancePref,
                base::DictValue().Set("theme", "sorbet").Set("autoFamily", ""));
  EXPECT_TRUE(SaveLook(prefs, kTerminalLook));
  EXPECT_EQ(kTerminalLook, ReadLook(prefs));
  EXPECT_EQ("sorbet", *prefs.GetDict(kAppearancePref).FindString("theme"));
  EXPECT_FALSE(SaveLook(prefs, "dark"));
  EXPECT_EQ(kTerminalLook, ReadLook(prefs));
  EXPECT_TRUE(SaveLook(prefs, kStandardLook));
  EXPECT_EQ(kStandardLook, ReadLook(prefs));
}

TEST(MagicanFramePaletteTest, AutoResolvesBothVariantsOfEveryFamily) {
  size_t families = 0;
  for (const auto& row : AllFramePalettes()) {
    if (row.mode != FrameMode::kLight) {
      if (row.id == "aurora") {
        EXPECT_EQ(ResolveFramePalette(row.id, /*dark=*/false), &row);
        EXPECT_EQ(ResolveFramePalette(row.id, /*dark=*/true), &row);
      } else {
        EXPECT_EQ(ResolveFramePalette(row.id, /*dark=*/false), nullptr);
      }
      continue;
    }
    ++families;
    EXPECT_EQ(ResolveFramePalette(row.id, /*dark=*/false), &row);
    const auto* dark = ResolveFramePalette(row.id, /*dark=*/true);
    ASSERT_TRUE(dark) << row.id;
    EXPECT_EQ(dark->mode, FrameMode::kDark);
  }
  EXPECT_EQ(families * 2 + 1, AllFramePalettes().size());
  EXPECT_EQ(ResolveFramePalette("unknown", /*dark=*/true), nullptr);
}

TEST(MagicanFramePalette, BakedTableHasTwentyFiveDistinctRows) {
  const auto rows = AllFramePalettes();
  EXPECT_EQ(rows.size(), 25u);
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
  EXPECT_EQ(ids.size(), 25u);
  EXPECT_EQ(colors.size(), 25u);
}

TEST(MagicanFramePalette, ChromeRolesReachContrastInEveryAppearance) {
  for (const FramePalette& palette : AllFramePalettes()) {
    const FramePalette row = GetNativeFramePalette(palette);
    SCOPED_TRACE(row.id);
    const auto toolbar = GetFrameToolbarColors(row);
    const SkColor address_hover = color_utils::GetResultingPaintColor(
        SkColorSetA(row.accent, 0x12), row.control);
    const SkColor selected = color_utils::GetResultingPaintColor(
        SkColorSetA(row.accent, 0x1f), row.raised);
    const SkColor selected_hover = color_utils::GetResultingPaintColor(
        SkColorSetA(row.accent, 0x33), row.raised);
    const SkColor engaged = color_utils::GetResultingPaintColor(
        SkColorSetA(row.accent, 0x33), row.surface);
    for (SkColor surface :
         {row.frame, row.surface, row.raised, row.control, row.tab,
          address_hover, selected, selected_hover, engaged}) {
      EXPECT_EQ(SkColorGetA(surface), SK_AlphaOPAQUE);
      EXPECT_GE(color_utils::GetContrastRatio(row.text, surface), 4.5f);
      EXPECT_GE(color_utils::GetContrastRatio(row.accent_ink, surface), 3.f);
    }
    EXPECT_GE(color_utils::GetContrastRatio(row.secondary_text, row.frame),
              4.5f);
    EXPECT_GE(color_utils::GetContrastRatio(row.secondary_text, row.control),
              4.5f);
    EXPECT_GE(color_utils::GetContrastRatio(row.secondary_text, address_hover),
              4.5f);
    EXPECT_GE(color_utils::GetContrastRatio(toolbar.divider, row.surface),
              color_utils::kMinimumVisibleContrastRatio);
    EXPECT_EQ(SkColorSetA(toolbar.thread_ink_drop, SK_AlphaOPAQUE),
              row.accent_ink);
  }
}

TEST(MagicanFramePalette, NativeFrameRolesReserveDriverHues) {
  ASSERT_EQ(AllFramePalettes().size(), 25u);
  for (const FramePalette& baked : AllFramePalettes()) {
    SCOPED_TRACE(baked.id);
    const FramePalette native = GetNativeFramePalette(baked);
    for (const SkColor color :
         {native.frame, native.surface, native.text, native.secondary_text,
          native.raised, native.control, native.tab, native.accent,
          native.secondary, native.accent_ink, native.border}) {
      SCOPED_TRACE(color);
      color_utils::HSL role;
      color_utils::SkColorToHSL(color, &role);
      if (role.s < 0.2) {
        continue;
      }
      for (const auto& driver : kDriverSwatches) {
        color_utils::HSL swatch;
        color_utils::SkColorToHSL(driver.hue, &swatch);
        const double degrees = 360.0 * std::abs(role.h - swatch.h);
        EXPECT_GT(std::min(degrees, 360.0 - degrees), 18.0);
      }
    }
  }
}

TEST(MagicanFramePalette, SorbetPaletteMarkUsesAccentSecondaryAndChrome) {
  const auto* sorbet = FindFramePalette("sorbet");
  ASSERT_TRUE(sorbet);
  EXPECT_EQ(sorbet->accent, SkColorSetRGB(0xe8, 0x50, 0x5f));
  EXPECT_EQ(sorbet->secondary, SkColorSetRGB(0x7a, 0x5c, 0xf0));
  EXPECT_EQ(sorbet->surface, SkColorSetRGB(0xff, 0xf4, 0xec));
  EXPECT_EQ(sorbet->text, SkColorSetRGB(0x2b, 0x22, 0x30));
}

TEST(MagicanFramePalette, StrongThemesKeepTheirPaperAndAccent) {
  const auto* mixtape = FindFramePalette("mixtape");
  const auto* longhand = FindFramePalette("longhand");
  const auto* mixtape_dark = FindFramePalette("mixtape-dark");
  ASSERT_TRUE(mixtape);
  ASSERT_TRUE(longhand);
  ASSERT_TRUE(mixtape_dark);
  EXPECT_EQ(mixtape->frame, SkColorSetRGB(0xe9, 0xd5, 0x9f));
  EXPECT_EQ(mixtape->surface, SkColorSetRGB(0xdc, 0xc6, 0x92));
  EXPECT_EQ(mixtape->accent_ink, SkColorSetRGB(0x78, 0x28, 0x1c));
  EXPECT_EQ(longhand->frame, SkColorSetRGB(0xf3, 0xea, 0xd6));
  EXPECT_EQ(longhand->tab, SkColorSetRGB(0xfa, 0xf3, 0xe0));
  EXPECT_EQ(mixtape_dark->text, SkColorSetRGB(0xe8, 0xc6, 0x6a));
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
  const auto linear = [](U8CPU channel) {
    const double c = channel / 255.0;
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * linear(SkColorGetR(color)) +
         0.7152 * linear(SkColorGetG(color)) +
         0.0722 * linear(SkColorGetB(color));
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
      dark_tabs.push_back(row.tab);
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
