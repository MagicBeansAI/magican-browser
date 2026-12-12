// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/theme/magican_terminal_look.h"

#include <algorithm>
#include <string>

#include "base/feature_list.h"
#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "build/build_config.h"
#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/magican_features.h"
#include "components/prefs/pref_service.h"
#include "ui/gfx/font.h"
#include "ui/gfx/font_list.h"

namespace magican::theme {

bool UsesTerminalLook(const BrowserWindowInterface* browser) {
  // The packaged theme document and Settings Look writer ship on macOS.
  if (!BUILDFLAG(IS_MAC) || !browser ||
      browser->GetType() != BrowserWindowInterface::Type::TYPE_NORMAL ||
      !base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3)) {
    return false;
  }
  const auto* profile = browser->GetProfile();
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord() &&
         profile->GetPrefs()->FindPreference(kAppearancePref) &&
         ReadLook(*profile->GetPrefs()) == kTerminalLook;
}

gfx::FontList TerminalFontList(const gfx::FontList& standard_font) {
  constexpr int kMinFontSize = 13;
  // A missing native family can resolve to the proportional system font.
  // Pick the first real match before constructing the FontList.
  static const base::NoDestructor<std::string> family([] {
    for (const char* name :
         {"JetBrains Mono", "IBM Plex Mono", "Menlo", "Monaco", "monospace"}) {
      gfx::Font font(name, kMinFontSize);
      if (base::EqualsCaseInsensitiveASCII(name, font.GetActualFontName())) {
        return std::string(name);
      }
    }
    return std::string("Menlo");
  }());
  return gfx::FontList({*family}, gfx::Font::NORMAL,
                       std::max(kMinFontSize, standard_font.GetFontSize()),
                       standard_font.GetFontWeight());
}

}  // namespace magican::theme
