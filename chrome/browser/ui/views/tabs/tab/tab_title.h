// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_TABS_TAB_TAB_TITLE_H_
#define CHROME_BROWSER_UI_VIEWS_TABS_TAB_TAB_TITLE_H_

#include <stdint.h>

#include <optional>
#include <string>

#include "ui/gfx/font_list.h"
#include "ui/views/controls/label.h"

// The class that is the view for the tab title. This is shared
// across both horizontal and vertical tab strip.
class TabTitle : public views::Label {
  METADATA_HEADER(TabTitle, views::Label)
 public:
  TabTitle();
  ~TabTitle() override;

  void SetTabText(std::u16string text);
  const std::u16string& tab_text() const { return tab_text_; }
  bool SetTerminalLook(bool terminal, int model_index);
  void SetVerticalRailTextAlpha(uint8_t alpha);

 private:
  void OnPaint(gfx::Canvas* canvas) override;
  void UpdateDisplayedText();

  std::u16string tab_text_;
  std::optional<gfx::FontList> standard_font_;
  int model_index_ = -1;
  uint8_t vertical_rail_text_alpha_ = 255;
};

#endif  // CHROME_BROWSER_UI_VIEWS_TABS_TAB_TAB_TITLE_H_
