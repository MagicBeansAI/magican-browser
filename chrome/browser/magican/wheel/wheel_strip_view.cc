// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_strip_view.h"

#include "base/strings/utf_string_conversions.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/magican/wheel/wheel_presentation.h"
#include "chrome/grit/generated_resources.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/animation/tween.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout.h"

namespace magican::wheel {

class WheelStripView::PositionView : public views::View,
                                     public gfx::AnimationDelegate {
  METADATA_HEADER(PositionView, views::View)

 public:
  PositionView() : settle_(this) {
    SetPreferredSize(gfx::Size(40, 20));
    SetCanProcessEventsWithinSubtree(false);
    SetVisible(false);
    GetViewAccessibility().SetIsIgnored(true);
  }

  void SetDriver(std::optional<WheelDriver> driver, base::TimeDelta duration) {
    SetVisible(driver.has_value());
    if (!driver) {
      settle_.Stop();
      driver_.reset();
      painted_driver_.reset();
      return;
    }
    if (driver == driver_) {
      if (duration.is_zero() && settle_.is_animating()) {
        settle_.Stop();
        displayed_position_ = target_position_;
        painted_driver_ = driver_;
        SchedulePaint();
      }
      return;
    }
    const bool first = !driver_.has_value();
    driver_ = driver;
    switch (*driver) {
      case WheelDriver::kYou:
        target_position_ = 0.f;
        break;
      case WheelDriver::kMagican:
        target_position_ = 1.f;
        break;
      case WheelDriver::kNeedsYou:
        target_position_ = 0.5f;
        break;
    }
    start_position_ = displayed_position_;
    settle_.Stop();
    if (first || duration.is_zero()) {
      displayed_position_ = target_position_;
      painted_driver_ = driver_;
    } else {
      settle_.SetDuration(duration);
      settle_.Start();
    }
    SchedulePaint();
  }

  void AnimationProgressed(const gfx::Animation* animation) override {
    const double progress = animation->GetCurrentValue();
    displayed_position_ = gfx::Tween::FloatValueBetween(
        motion::EaseSettle(progress), start_position_, target_position_);
    if (progress >= 0.5) {
      painted_driver_ = driver_;
    }
    SchedulePaint();
  }

  void AnimationEnded(const gfx::Animation* animation) override {
    displayed_position_ = target_position_;
    painted_driver_ = driver_;
    SchedulePaint();
  }

  void OnPaint(gfx::Canvas* canvas) override {
    const ui::ColorProvider* colors = GetColorProvider();
    if (!colors || !painted_driver_ || width() < 18) {
      return;
    }
    constexpr float kTrackHeight = 16.f;
    constexpr float kInset = 9.f;
    const float center_y = height() / 2.f;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(colors->GetColor(ui::kColorSysSurfaceVariant));
    canvas->DrawRoundRect(
        gfx::RectF(0.f, center_y - kTrackHeight / 2.f, width(), kTrackHeight),
        kTrackHeight / 2.f, flags);
    flags.setColor(colors->GetColor(DriverHueColorId(*painted_driver_)));
    const float radius = *painted_driver_ == WheelDriver::kNeedsYou ? 4.f : 6.f;
    const float center_x = gfx::Tween::FloatValueBetween(
        displayed_position_, kInset, width() - kInset);
    canvas->DrawCircle(gfx::PointF(center_x, center_y), radius, flags);
  }

 private:
  std::optional<WheelDriver> driver_;
  std::optional<WheelDriver> painted_driver_;
  float displayed_position_ = 0.5f;
  float start_position_ = 0.5f;
  float target_position_ = 0.5f;
  gfx::LinearAnimation settle_;
};

BEGIN_METADATA(WheelStripView, PositionView)
END_METADATA

WheelStripView::WheelStripView(ActionCallback action)
    : action_(std::move(action)), handover_(this) {
  SetID(kWheelStripViewId);
  handover_.SetDuration(HandoffDuration());
  auto* rows = SetLayoutManager(std::make_unique<views::BoxLayout>(
      views::BoxLayout::Orientation::kVertical));
  foreign_notice_ = AddChildView(std::make_unique<views::Label>(
      l10n_util::GetStringUTF16(IDS_MAGICAN_FOREIGN_DEVTOOLS_ATTACHED)));
  constexpr SkColor kForeignBackground = SkColorSetRGB(29, 27, 31);
  foreign_notice_->SetBackground(
      views::CreateSolidBackground(kForeignBackground));
  foreign_notice_->SetBackgroundColor(kForeignBackground);
  foreign_notice_->SetEnabledColor(SK_ColorWHITE);
  foreign_notice_->SetSubpixelRenderingEnabled(false);
  foreign_notice_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  foreign_notice_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(0, 10)));
  foreign_notice_->SetPreferredSize(gfx::Size(0, kWheelStripRowHeight));
  foreign_notice_->SetVisible(false);

  wheel_row_ = AddChildView(std::make_unique<views::View>());
  rows->SetFlexForView(wheel_row_, 1);
  auto* layout = wheel_row_->SetLayoutManager(std::make_unique<views::BoxLayout>(
      views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(6, 10), 8));
  position_ = wheel_row_->AddChildView(std::make_unique<PositionView>());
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
  foreign_notice_->SetVisible(decision_.foreign_control);
  wheel_row_->SetVisible(!decision_.message.empty());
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
  position_->SetDriver(decision_.guard ? std::nullopt : decision_.driver,
                       duration);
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
  position_->SetDriver(decision_.guard ? std::nullopt : decision_.driver,
                       HandoffDuration());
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
