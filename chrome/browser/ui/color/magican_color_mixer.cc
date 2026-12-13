// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/color/magican_color_mixer.h"

#include "chrome/browser/magican/theme/magican_driver_colors.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "ui/color/color_id.h"
#include "ui/color/color_mixer.h"
#include "ui/color/color_provider.h"
#include "ui/color/color_provider_key.h"
#include "ui/color/color_recipe.h"

namespace {

void AddDriver(ui::ColorMixer& mixer,
               bool dark,
               const magican::theme::DriverSwatch& swatch,
               ui::ColorId hue,
               ui::ColorId background,
               ui::ColorId foreground) {
  // The hue is the same in both modes. Only the chip adapts to the frame.
  mixer[hue] = {swatch.hue};
  mixer[background] = {dark ? swatch.dark_background
                            : swatch.light_background};
  mixer[foreground] = {dark ? swatch.dark_foreground
                            : swatch.light_foreground};
}

}  // namespace

void AddMagicanColorMixer(ui::ColorProvider* provider,
                          const ui::ColorProviderKey& key) {
  ui::ColorMixer& mixer = provider->AddMixer();
  // The Magican frame supplier gives Thread the theme accent ink drop.
  mixer[kColorMagicanComposerAccent] = {ui::kColorSysPrimary};
  mixer[kColorMagicanComposerAccentInk] = {ui::kColorSysPrimary};
  mixer[kColorMagicanFrameLine] = {kColorToolbarContentAreaSeparator};
  mixer[kColorMagicanThreadInkDrop] = {kColorToolbarInkDropRipple};
  mixer[kColorMagicanToolbarButtonHover] = {ui::kColorSysStateHover};
  mixer[kColorMagicanToolbarButtonPressed] = {ui::kColorSysStatePressed};
  mixer[kColorMagicanToolbarFocus] = {ui::kColorFocusableBorderFocused};
  mixer[kColorMagicanVerticalTabControlIcon] = {ui::kColorIcon};
  mixer[kColorMagicanVerticalTabControlSelectedIcon] = {
      ui::kColorSysOnTonalContainer};
  mixer[kColorMagicanVerticalTabControlHover] = {
      ui::kColorSysStateHoverOnSubtle};

  const bool dark = key.color_mode == ui::ColorProviderKey::ColorMode::kDark;
  AddDriver(mixer, dark, magican::theme::kDriverYou, kColorMagicanDriverYou,
            kColorMagicanDriverYouBackground,
            kColorMagicanDriverYouForeground);
  AddDriver(mixer, dark, magican::theme::kDriverAgent,
            kColorMagicanDriverAgent, kColorMagicanDriverAgentBackground,
            kColorMagicanDriverAgentForeground);
  AddDriver(mixer, dark, magican::theme::kDriverNeedsYou,
            kColorMagicanDriverNeedsYou, kColorMagicanDriverNeedsYouBackground,
            kColorMagicanDriverNeedsYouForeground);
  AddDriver(mixer, dark, magican::theme::kDriverDone, kColorMagicanDriverDone,
            kColorMagicanDriverDoneBackground,
            kColorMagicanDriverDoneForeground);
  AddDriver(mixer, dark, magican::theme::kDriverPeer, kColorMagicanDriverPeer,
            kColorMagicanDriverPeerBackground,
            kColorMagicanDriverPeerForeground);
  AddDriver(mixer, dark, magican::theme::kDriverRec, kColorMagicanDriverRec,
            kColorMagicanDriverRecBackground,
            kColorMagicanDriverRecForeground);
}
