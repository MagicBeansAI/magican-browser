// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_GROUP_COLOR_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_GROUP_COLOR_H_

#include <array>
#include <string_view>

#include "chrome/browser/magican/automation/surface_title.h"
#include "components/tab_groups/tab_group_color.h"

namespace magican::automation {

// The colour for a tab group Magican makes, picked by hashing `key` over
// kGroupColorNames. Never a driver hue: driver hues are reserved in the
// frame (design-language.html, theme rule 3).
inline tab_groups::TabGroupColorId GroupColorFor(std::string_view key) {
  // kGroupColorNames' order. A std::array: it is indexed at run time
  // (unsafe-buffers, docs/unsafe_buffers.md).
  static constexpr auto kColors = std::to_array<tab_groups::TabGroupColorId>({
      tab_groups::TabGroupColorId::kGrey,
      tab_groups::TabGroupColorId::kCyan,
      tab_groups::TabGroupColorId::kPink,
  });
  static_assert(kColors.size() == kGroupColorNames.size());
  return kColors[GroupColorIndex(key)];
}

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_GROUP_COLOR_H_
