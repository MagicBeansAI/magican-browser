// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_strip_view.h"

#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/magican/wheel/wheel_presentation.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/grit/generated_resources.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/color/color_provider.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/animation/tween.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/geometry/transform.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/fill_layout.h"

namespace magican::wheel {

WheelStripView::WheelStripView(ActionCallback action)
    : action_(std::move(action)), handover_(this), settle_(this) {
  SetID(kWheelStripViewId);
  handover_.SetDuration(HandoffDuration());
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);
  layer()->SetMasksToBounds(true);
  SetLayoutManager(std::make_unique<views::FillLayout>());
  bands_ = AddChildView(std::make_unique<views::View>());
  bands_->SetPaintToLayer();
  bands_->layer()->SetFillsBoundsOpaquely(false);
  bands_->SetLayoutManager(std::make_unique<views::BoxLayout>(
      views::BoxLayout::Orientation::kVertical));
  wheel_row_ = bands_->AddChildView(std::make_unique<views::View>());
  wheel_row_->SetPreferredSize(gfx::Size(0, kWheelStripRowHeight));
  auto* layout = wheel_row_->SetLayoutManager(std::make_unique<views::BoxLayout>(
      views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(6, 10), 8));
  foreign_notice_ = wheel_row_->AddChildView(std::make_unique<views::Label>(
      l10n_util::GetStringUTF16(IDS_MAGICAN_FOREIGN_DEVTOOLS_ATTACHED)));
  constexpr SkColor kForeignBackground = SkColorSetRGB(29, 27, 31);
  foreign_notice_->SetBackground(
      views::CreateSolidBackground(kForeignBackground));
  foreign_notice_->SetBackgroundColor(kForeignBackground);
  foreign_notice_->SetEnabledColor(SK_ColorWHITE);
  foreign_notice_->SetSubpixelRenderingEnabled(false);
  foreign_notice_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  foreign_notice_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(0, 8)));
  foreign_notice_->SetVisible(false);
  layout->SetFlexForView(foreign_notice_, 1);
  wheel_row_->SetVisible(false);
  message_ = wheel_row_->AddChildView(std::make_unique<views::Label>());
  message_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  message_->SetPaintToLayer();
  message_->layer()->SetFillsBoundsOpaquely(false);
  message_->SetSubpixelRenderingEnabled(false);
  layout->SetFlexForView(message_, 1);
  button_ = wheel_row_->AddChildView(std::make_unique<views::LabelButton>(
      base::BindRepeating(&WheelStripView::OnAction, base::Unretained(this)),
      std::u16string()));
  button_->SetVisible(false);
  capture_ = bands_->AddChildView(std::make_unique<views::Label>());
  capture_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  capture_->SetSubpixelRenderingEnabled(false);
  capture_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(0, 10)));
  capture_->SetPreferredSize(gfx::Size(0, kWheelStripRowHeight));
  capture_->SetVisible(false);
  SetPreferredSize(gfx::Size());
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

void WheelStripView::SetBands(const WheelStripDecision& decision,
                              const std::u16string& capture_status) {
  SetDecision(decision);
  capture_->SetText(capture_status);
  capture_->SetVisible(!capture_status.empty());
  const int rows = static_cast<int>(wheel_row_->GetVisible()) +
                   static_cast<int>(capture_->GetVisible());
  if (rows == row_count_) {
    return;
  }
  const bool showing_more = rows > row_count_;
  row_count_ = rows;
  SetPreferredSize(gfx::Size(0, rows * kWheelStripRowHeight));
  settle_.Stop();
  const base::TimeDelta duration = HandoffDuration();
  if (showing_more && !duration.is_zero()) {
    SetSettleOffset(-8.f);
    settle_.SetDuration(duration);
    settle_.Start();
  } else {
    SetSettleOffset(0.f);
  }
}

void WheelStripView::SetDecision(const WheelStripDecision& decision) {
  const std::u16string previous(message_->GetText());
  decision_ = decision;
  foreign_notice_->SetVisible(decision_.foreign_control);
  wheel_row_->SetVisible(decision_.foreign_control || !decision_.message.empty());
  message_->SetVisible(!decision_.message.empty());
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
  const base::TimeDelta duration = HandoffDuration();
  if (previous != next && !duration.is_zero()) {
    handover_.SetDuration(duration);
    handover_.Start();
  } else if (message_->layer()) {
    message_->layer()->SetOpacity(1.f);
  }
  ApplyColors();
}

void WheelStripView::SetMotionLevel(motion::Level level) {
  if (motion_level_ == level) {
    return;
  }
  motion_level_ = level;
  if (HandoffDuration().is_zero()) {
    settle_.Stop();
    SetSettleOffset(0.f);
    handover_.Stop();
    message_->layer()->SetOpacity(1.f);
  }
}

base::TimeDelta WheelStripView::HandoffDuration() const {
  return motion_level_
             ? motion::DurationFor(*motion_level_, motion::kDurHandoff)
             : motion::Dur(motion::kDurHandoff);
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
  wheel_row_->SetBackground(views::CreateSolidBackground(background));
  message_->SetEnabledColor(foreground);
  message_->SetBackgroundColor(background);
  button_->SetEnabledTextColors(foreground);
  const SkColor capture_background = colors->GetColor(kColorMagicanDriverRecBackground);
  capture_->SetBackground(views::CreateSolidBackground(capture_background));
  capture_->SetBackgroundColor(capture_background);
  capture_->SetEnabledColor(kColorMagicanDriverRecForeground);
}

void WheelStripView::OnThemeChanged() {
  views::View::OnThemeChanged();
  ApplyColors();
}

void WheelStripView::AnimationProgressed(const gfx::Animation* animation) {
  if (animation == &settle_) {
    SetSettleOffset(-8.f * (1.f - motion::EaseSettle(animation->GetCurrentValue())));
    return;
  }
  if (animation != &handover_ || !message_ || !message_->layer()) {
    return;
  }
  message_->layer()->SetOpacity(gfx::Tween::FloatValueBetween(
      animation->GetCurrentValue(), 0.35f, 1.f));
}

void WheelStripView::AnimationEnded(const gfx::Animation* animation) {
  if (animation == &settle_) {
    SetSettleOffset(0.f);
  }
}

void WheelStripView::SetSettleOffset(float y) {
  gfx::Transform transform;
  transform.Translate(0.f, y);
  bands_->SetTransform(transform);
}

BEGIN_METADATA(WheelStripView)
END_METADATA

}  // namespace magican::wheel
