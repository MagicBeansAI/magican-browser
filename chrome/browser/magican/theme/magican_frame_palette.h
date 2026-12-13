// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_THEME_MAGICAN_FRAME_PALETTE_H_
#define CHROME_BROWSER_MAGICAN_THEME_MAGICAN_FRAME_PALETTE_H_

#include <stddef.h>

#include <string_view>

#include "base/containers/span.h"
#include "third_party/skia/include/core/SkColor.h"

class PrefService;

namespace user_prefs {
class PrefRegistrySyncable;
}

namespace magican::theme {

// Profile pref. The default is the shared store's default theme.
inline constexpr char kThemeIdPref[] = "magican.theme_id";
inline constexpr char kAppearancePref[] = "magican.appearance";
inline constexpr char kAppearanceLookKey[] = "look";
inline constexpr char kStandardLook[] = "standard";
inline constexpr char kTerminalLook[] = "terminal";
inline constexpr char kThemePickerSeenPref[] = "magican.theme_picker_seen";
inline constexpr char kThemeMotionPref[] = "magican.theme_motion";
inline constexpr char kDefaultThemeId[] = "sorbet";

// Longer ids are not in the baked table. Callers reject them before lookup.
inline constexpr size_t kMaxThemeIdLength = 64;

// `light` and `dark` from the token export. Not derived from the id again.
enum class FrameMode { kLight, kDark };

// One row of resolved Unified UI Frame and Paper roles for browser chrome.
struct FramePalette {
  std::string_view id;
  FrameMode mode;
  SkColor frame;
  SkColor surface;
  SkColor text;
  SkColor secondary_text;
  SkColor raised;
  SkColor control;
  SkColor tab;
  SkColor accent;
  // Paper secondary. The toolbar palette mark uses it as the middle wedge.
  SkColor secondary;
  SkColor accent_ink;
  SkColor border;
};

// Toolbar marks follow the supplied native frame palette.
struct FrameToolbarColors {
  SkColor thread_ink_drop;
  SkColor divider;
};

// Across all appearances, neutralize native frame roles within 18° of a
// driver hue at 0.2 or higher HSL saturation. Baked page colors and the
// separately supplied driver/status colors retain their values.
FramePalette GetNativeFramePalette(const FramePalette& palette);

FrameToolbarColors GetFrameToolbarColors(const FramePalette& palette);

// Null when `id` is not one of the 24 baked ids. Retired aliases are not
// accepted here; the page maps those before it publishes.
const FramePalette* FindFramePalette(std::string_view id);

// The appearance family is identified by its light member.
const FramePalette* ResolveFramePalette(std::string_view family, bool dark);

base::span<const FramePalette> AllFramePalettes();

std::string_view ReadLook(const PrefService& prefs);
bool SaveLook(PrefService& prefs, std::string_view look);

void RegisterProfilePrefs(user_prefs::PrefRegistrySyncable* registry);

}  // namespace magican::theme

#endif  // CHROME_BROWSER_MAGICAN_THEME_MAGICAN_FRAME_PALETTE_H_
