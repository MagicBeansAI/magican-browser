// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/tabs/tab/tab_title.h"

#include <utility>

#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "build/build_config.h"
#include "chrome/browser/magican/theme/magican_terminal_look.h"
#include "chrome/browser/ui/tab_contents/core_tab_helper.h"
#include "chrome/browser/ui/views/chrome_typography.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/gfx/canvas.h"
#include "ui/views/accessibility/view_accessibility.h"

TabTitle::TabTitle()
    : views::Label(
          u"",
          BUILDFLAG(IS_MAC)
              ? static_cast<int>(CONTEXT_MAGICAN_FRAME_TEXT)
              : static_cast<int>(views::style::CONTEXT_LABEL)) {
  SetHorizontalAlignment(gfx::ALIGN_TO_HEAD);
  SetElideBehavior(gfx::FADE_TAIL);
  SetHandlesTooltips(false);
  SetAutoColorReadabilityEnabled(false);
  SetTabText(CoreTabHelper::GetDefaultTitle());
  SetBackgroundColor(SK_ColorTRANSPARENT);
  // Title paints on top of an opaque region (the tab background) of a
  // non-opaque layer (the tabstrip's layer), which cannot currently be detected
  // by the subpixel-rendering opacity check.
  SetSkipSubpixelRenderingOpacityCheck(true);
  SetCanProcessEventsWithinSubtree(false);
  SetCollapseWhenHidden(true);
}

TabTitle::~TabTitle() = default;

void TabTitle::SetTabText(std::u16string text) {
  tab_text_ = std::move(text);
  UpdateDisplayedText();
}

bool TabTitle::SetTerminalLook(bool terminal, int model_index) {
  const bool changed = terminal != standard_font_.has_value();
  if (terminal && !standard_font_) {
    standard_font_ = font_list();
    SetFontList(magican::theme::TerminalFontList(*standard_font_));
    GetViewAccessibility().SetIsIgnored(true);
  } else if (!terminal && standard_font_) {
    SetFontList(*standard_font_);
    standard_font_.reset();
    GetViewAccessibility().SetIsIgnored(false);
  }
  const int index = terminal ? model_index : -1;
  if (model_index_ != index) {
    model_index_ = index;
    UpdateDisplayedText();
  }
  return changed;
}

void TabTitle::SetVerticalRailTextAlpha(uint8_t alpha) {
  if (vertical_rail_text_alpha_ != alpha) {
    vertical_rail_text_alpha_ = alpha;
    SchedulePaint();
  }
}

void TabTitle::OnPaint(gfx::Canvas* canvas) {
  if (vertical_rail_text_alpha_ == 0) {
    return;
  }
  const bool fading = vertical_rail_text_alpha_ != 255;
  if (fading) {
    canvas->SaveLayerAlpha(vertical_rail_text_alpha_, GetLocalBounds());
  }
  views::Label::OnPaint(canvas);
  if (fading) {
    canvas->Restore();
  }
}

void TabTitle::UpdateDisplayedText() {
  if (model_index_ < 0) {
    SetText(tab_text_);
  } else {
    SetText(base::StrCat(
        {base::NumberToString16(model_index_ + 1), u":", tab_text_}));
  }
}

BEGIN_METADATA(TabTitle)
END_METADATA
