// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_TABS_COMMON_TAB_GROUP_STYLE_H_
#define CHROME_BROWSER_UI_VIEWS_TABS_COMMON_TAB_GROUP_STYLE_H_

#include <optional>

#include "chrome/browser/ui/views/tabs/shared/tab_strip_types.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/point.h"

namespace views {
class View;
}

// Default styling of tab groups.
class TabGroupStyle {
 public:
  TabGroupStyle() = delete;

  static int GetTabGroupOverlapAdjustment(const views::View* view);
  static int GetChipCornerRadius(
      TabStripOrientation orientation = TabStripOrientation::kHorizontal);
  static int GetFocusedChipCornerRadius(
      TabStripOrientation orientation = TabStripOrientation::kHorizontal);
  static int GetEmptyChipSize();
  static int GetFocusedChipHeight();
  static gfx::Point GetTitleChipOffset(
      std::optional<int> chip_height = std::nullopt,
      const views::View* view = nullptr);
  static gfx::Insets GetInsetsForHeaderChip(
      TabStripOrientation orientation = TabStripOrientation::kHorizontal);
  static gfx::Insets GetInsetsForFocusedHeaderChip();
  static gfx::Insets GetInsetsForFocusedUnfocusChip();
  // Returns the horizontal padding between adjacent tab group headers when
  // collapsed.
  static int GetPaddingBetweenCollapsedHeaders(const views::View* view);
  // Returns the leading padding for a tab group header when it is the first
  // item in the tab strip.
  static int GetLeadingGroupHeaderPadding(const views::View* view);
};

#endif  // CHROME_BROWSER_UI_VIEWS_TABS_COMMON_TAB_GROUP_STYLE_H_
