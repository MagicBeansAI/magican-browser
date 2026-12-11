// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_strip_view.h"

#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/magican/wheel/wheel_presentation.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/color/color_provider.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/animation/tween.h"
#include "ui/views/background.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout.h"

namespace magican::wheel {

WheelStripView::WheelStripView(ActionCallback action)
    : action_(std::move(action)), handover_(this) {
  SetID(kWheelStripViewId);
  handover_.SetDuration(motion::Dur(motion::kDurHandoff));
  auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
      views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(6, 10), 8));
  message_ = AddChildView(std::make_unique<views::Label>());
  message_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  message_->SetPaintToLayer();
  message_->layer()->SetFillsBoundsOpaquely(false);
  message_->SetSubpixelRenderingEnabled(false);
  layout->SetFlexForView(message_, 1);
  button_ = AddChildView(std::make_unique<views::LabelButton>(
      base::BindRepeating(&WheelStripView::OnAction, base::Unretained(this)),
      std::u16string()));
  button_->SetVisible(false);
}

WheelStripView::~WheelStripView() = default;

std::u16string WheelStripView::ActionLabel() const {
  switch (decision_.action) {
    case WheelStripAction::kTakeOver:
      return u"Take over";
    case WheelStripAction::kHandBack:
      return u"Hand back";
    case WheelStripAction::kResume:
      return u"Resume";
    case WheelStripAction::kNone:
      return std::u16string();
  }
}

void WheelStripView::SetDecision(const WheelStripDecision& decision) {
  const std::u16string previous(message_->GetText());
  decision_ = decision;
  const std::u16string next = base::UTF8ToUTF16(decision_.message);
  message_->SetText(next);
  const bool show_button = decision_.action != WheelStripAction::kNone;
  button_->SetVisible(show_button);
  if (show_button) {
    button_->SetText(ActionLabel());
    button_->SetEnabled(decision_.action_enabled);
    button_->SetTooltipText(
        decision_.action_enabled
            ? std::u16string(button_->GetText())
            : base::UTF8ToUTF16(decision_.disabled_reason));
  }
  const base::TimeDelta duration = motion::Dur(motion::kDurHandoff);
  if (previous != next && !duration.is_zero()) {
    handover_.SetDuration(duration);
    handover_.Start();
  } else if (message_->layer()) {
    message_->layer()->SetOpacity(1.f);
  }
  ApplyColors();
}

void WheelStripView::OnAction() {
  const WheelStripCall call = CallFor(decision_);
  if (call == WheelStripCall::kNone || action_.is_null()) {
    return;
  }
  action_.Run(call);
}

void WheelStripView::ApplyColors() {
  const ui::ColorProvider* colors = GetColorProvider();
  if (!colors || !message_) {
    return;
  }
  const WheelDriver hue =
      decision_.guard ? WheelDriver::kNeedsYou
                      : decision_.driver.value_or(WheelDriver::kMagican);
  const SkColor background = colors->GetColor(DriverBackgroundColorId(hue));
  const SkColor foreground = colors->GetColor(DriverForegroundColorId(hue));
  SetBackground(views::CreateSolidBackground(background));
  message_->SetEnabledColor(foreground);
  message_->SetBackgroundColor(background);
  button_->SetEnabledTextColors(foreground);
}

void WheelStripView::OnThemeChanged() {
  views::View::OnThemeChanged();
  ApplyColors();
}

void WheelStripView::AnimationProgressed(const gfx::Animation* animation) {
  if (animation != &handover_ || !message_ || !message_->layer()) {
    return;
  }
  message_->layer()->SetOpacity(gfx::Tween::FloatValueBetween(
      animation->GetCurrentValue(), 0.35f, 1.f));
}

BEGIN_METADATA(WheelStripView)
END_METADATA

}  // namespace magican::wheel
