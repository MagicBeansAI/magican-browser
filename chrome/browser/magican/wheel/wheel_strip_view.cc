// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_strip_view.h"

#include <cmath>
#include <utility>

#include "base/strings/utf_string_conversions.h"
#include "base/trace_event/trace_event.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/magican/wheel/wheel_presentation.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/grit/generated_resources.h"
#include "components/viz/common/frame_timing_details.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider.h"
#include "ui/compositor/compositor.h"
#include "ui/compositor/layer.h"
#include "ui/events/event.h"
#include "ui/gfx/animation/tween.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/geometry/transform.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/fill_layout.h"
#include "ui/views/style/typography.h"
#include "ui/views/widget/widget.h"

namespace magican::wheel {
namespace {

WheelDriver StripDriver(const WheelStripDecision& decision) {
  return decision.guard ? WheelDriver::kNeedsYou
                        : decision.driver.value_or(WheelDriver::kMagican);
}

}  // namespace

class WheelStripView::WheelRow : public views::View {
 public:
  void SetWipe(WheelDriver outgoing, WheelDriver incoming, double progress) {
    outgoing_ = outgoing;
    incoming_ = incoming;
    progress_ = progress;
    SchedulePaint();
  }

 protected:
  void OnPaintBackground(gfx::Canvas* canvas) override {
    const ui::ColorProvider* colors = GetColorProvider();
    if (!colors) {
      return;
    }
    // Paint separate outgoing and incoming regions: driver colors never mix.
    canvas->FillRect(GetLocalBounds(),
                     colors->GetColor(DriverBackgroundColorId(outgoing_)));
    const int incoming_width = WheelHandoffWipeWidth(
        width(), motion::EaseSettle(progress_));
    canvas->FillRect(GetMirroredRect(gfx::Rect(0, 0, incoming_width, height())),
                     colors->GetColor(DriverBackgroundColorId(incoming_)));
  }

 private:
  WheelDriver outgoing_ = WheelDriver::kMagican;
  WheelDriver incoming_ = WheelDriver::kMagican;
  double progress_ = 1.0;
};

// The capture strip's rec dot (design-language.html, .recdot): a nine-point
// circle in the rec hue with a soft four-point ring, leading the copy. It is
// a fact marker, not an alarm, and it shows only while capture is live.
class WheelStripView::RecDot : public views::View {
 public:
  RecDot() {
    SetVisible(false);
    const int extent = 2 * kRing + kDot;
    SetPreferredSize(gfx::Size(extent, extent));
  }

  void OnPaint(gfx::Canvas* canvas) override {
    const ui::ColorProvider* colors = GetColorProvider();
    if (!colors) {
      return;
    }
    const SkColor rec = colors->GetColor(kColorMagicanDriverRec);
    const gfx::PointF center(width() / 2.0, height() / 2.0);
    cc::PaintFlags ring;
    ring.setAntiAlias(true);
    ring.setColor(SkColorSetA(rec, 51));  // The design's 20% ring.
    canvas->DrawCircle(center, kRing + kDot / 2.0, ring);
    cc::PaintFlags dot;
    dot.setAntiAlias(true);
    dot.setColor(rec);
    canvas->DrawCircle(center, kDot / 2.0, dot);
  }

 private:
  static constexpr float kDot = 9.f;
  static constexpr float kRing = 4.f;
};

class WheelStripView::PositionView : public views::LabelButton {
  METADATA_HEADER(PositionView, views::LabelButton)

 public:
  explicit PositionView(PressedCallback callback)
      : views::LabelButton(std::move(callback)), settle_(this) {
    UseWheelHandoffClock(settle_);
    SetBorder(
        views::CreateEmptyBorder(gfx::Insets::TLBR(0, kTrackWidth + 8, 0, 4)));
    SetVisible(false);
    SetAction({}, false, {});
  }

  bool OnMousePressed(const ui::MouseEvent& event) override {
    NotePress(event.time_stamp());
    return views::LabelButton::OnMousePressed(event);
  }

  void OnMouseReleased(const ui::MouseEvent& event) override {
    pending_press_.reset();
    views::LabelButton::OnMouseReleased(event);
  }

  void OnMouseCaptureLost() override {
    pending_press_.reset();
    views::LabelButton::OnMouseCaptureLost();
  }

  bool OnKeyPressed(const ui::KeyEvent& event) override {
    NotePress(event.time_stamp());
    return views::LabelButton::OnKeyPressed(event);
  }

  bool OnKeyReleased(const ui::KeyEvent& event) override {
    pending_press_.reset();
    return views::LabelButton::OnKeyReleased(event);
  }

  void SetAction(std::u16string label,
                 bool enabled,
                 std::u16string disabled_reason) {
    const bool has_action = !label.empty();
    SetTooltipText(enabled ? label : std::move(disabled_reason));
    SetText(label);
    SetEnabled(has_action && enabled);
    SetCanProcessEventsWithinSubtree(has_action);
    GetViewAccessibility().SetIsIgnored(!has_action);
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
        FinishPosition();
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
      case WheelDriver::kPeer:
        // Another driver at the far end, like Magican: the wheel is held
        // away from the person watching.
        target_position_ = 1.f;
        break;
    }
    start_position_ = displayed_position_;
    settle_.Stop();
    if (first || duration.is_zero() || !IsDrawn()) {
      displayed_position_ = target_position_;
      painted_driver_ = driver_;
    } else {
      settle_.SetDuration(duration);
      settle_.Start();
    }
    SchedulePaint();
  }

  void AnimationProgressed(const gfx::Animation* animation) override {
    if (animation != &settle_) {
      views::LabelButton::AnimationProgressed(animation);
      return;
    }
    if (!IsDrawn()) {
      settle_.Stop();
      FinishPosition();
      return;
    }
    const double progress = animation->GetCurrentValue();
    displayed_position_ = gfx::Tween::FloatValueBetween(
        motion::EaseSettle(progress), start_position_, target_position_);
    if (progress >= 0.5) {
      painted_driver_ = driver_;
    }
    SchedulePaint();
  }

  void AnimationEnded(const gfx::Animation* animation) override {
    if (animation == &settle_) {
      FinishPosition();
    } else {
      views::LabelButton::AnimationEnded(animation);
    }
  }

  void VisibilityChanged(views::View* starting_from, bool visible) override {
    views::LabelButton::VisibilityChanged(starting_from, visible);
    if (!visible && settle_.is_animating()) {
      settle_.Stop();
      FinishPosition();
    }
  }

 private:
  static constexpr int kTrackWidth = 40;

  void NotePress(base::TimeTicks at) {
    if (GetEnabled() && !pending_press_) {
      pending_press_ = at.is_null() ? base::TimeTicks::Now() : at;
    }
  }

  // Record only after the pressed knob was painted, and only when a compositor
  // reports a successful presentation. This is not an action completion time.
  void TracePresentedPress() {
    if (!pending_press_ || GetState() != STATE_PRESSED) {
      return;
    }
    auto* widget = GetWidget();
    auto* compositor = widget ? widget->GetCompositor() : nullptr;
    if (!compositor) {
      pending_press_.reset();
      return;
    }
    const base::TimeTicks at = *pending_press_;
    pending_press_.reset();
    compositor->RequestSuccessfulPresentationTimeForNextFrame(base::BindOnce(
        [](base::TimeTicks start, const viz::FrameTimingDetails& frame) {
          const auto presented = frame.presentation_feedback.timestamp;
          if (presented < start) {
            return;
          }
          const auto latency = presented - start;
          TRACE_EVENT_INSTANT("ui", "Magican.WheelPressPresented",
                              "latency_us", latency.InMicroseconds(),
                              "within_ack_deadline",
                              latency <= motion::kDeadlineAck);
        },
        at));
  }


  void FinishPosition() {
    displayed_position_ = target_position_;
    painted_driver_ = driver_;
    SchedulePaint();
  }

  void PaintButtonContents(gfx::Canvas* canvas) override {
    const ui::ColorProvider* colors = GetColorProvider();
    if (!colors || !painted_driver_ || width() < kTrackWidth) {
      return;
    }
    constexpr float kTrackHeight = 16.f;
    constexpr float kInset = 9.f;
    const float track_x = GetMirroredXForRect(gfx::Rect(0, 0, kTrackWidth, 0));
    const float center_y = height() / 2.f;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(colors->GetColor(ui::kColorSysSurfaceVariant));
    canvas->DrawRoundRect(gfx::RectF(track_x, center_y - kTrackHeight / 2.f,
                                     kTrackWidth, kTrackHeight),
                          kTrackHeight / 2.f, flags);
    flags.setColor(colors->GetColor(DriverHueColorId(*painted_driver_)));
    const float radius =
        (*painted_driver_ == WheelDriver::kNeedsYou ? 4.f : 6.f) -
        (GetState() == STATE_PRESSED ? 1.f : 0.f);
    const float center_x = gfx::Tween::FloatValueBetween(
        displayed_position_, track_x + kInset, track_x + kTrackWidth - kInset);
    canvas->DrawCircle(gfx::PointF(center_x, center_y), radius, flags);
    TracePresentedPress();
  }

  std::optional<base::TimeTicks> pending_press_;
  std::optional<WheelDriver> driver_;
  std::optional<WheelDriver> painted_driver_;
  float displayed_position_ = 0.5f;
  float start_position_ = 0.5f;
  float target_position_ = 0.5f;
  gfx::LinearAnimation settle_;
};

BEGIN_METADATA(WheelStripView, PositionView)
END_METADATA

// The capture band under the wheel band. Both use the shared status-strip row.
class WheelStripView::CaptureStrip : public views::View {
 public:
  CaptureStrip() { SetPreferredSize(gfx::Size(0, kStatusStripRowDip)); }
};

WheelStripView::WheelStripView(ActionCallback action)
    : action_(std::move(action)), handover_(this), settle_(this) {
  SetID(kWheelStripViewId);
  UseWheelHandoffClock(handover_);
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
  wheel_row_ = bands_->AddChildView(std::make_unique<WheelRow>());
  wheel_row_->SetPreferredSize(gfx::Size(0, kStatusStripRowDip));
  auto* layout =
      wheel_row_->SetLayoutManager(std::make_unique<views::BoxLayout>(
          views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(2, 10),
          8));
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
  position_ = wheel_row_->AddChildView(std::make_unique<PositionView>(
      base::BindRepeating(&WheelStripView::OnAction, base::Unretained(this))));
  auto* copy = wheel_row_->AddChildView(std::make_unique<views::View>());
  layout->SetFlexForView(copy, 1);
  auto* wheel_copy_layout =
      copy->SetLayoutManager(std::make_unique<views::BoxLayout>(
          views::BoxLayout::Orientation::kVertical));
  wheel_copy_layout->set_main_axis_alignment(
      views::BoxLayout::MainAxisAlignment::kCenter);
  message_ = copy->AddChildView(std::make_unique<views::Label>());
  message_->SetTextStyle(views::style::STYLE_EMPHASIZED);
  message_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  message_->SetSubpixelRenderingEnabled(false);
  detail_ = copy->AddChildView(std::make_unique<views::Label>());
  detail_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  detail_->SetSubpixelRenderingEnabled(false);
  detail_->SetVisible(false);
  button_ = wheel_row_->AddChildView(std::make_unique<views::LabelButton>(
      base::BindRepeating(&WheelStripView::OnAction, base::Unretained(this)),
      std::u16string()));
  button_->SetVisible(false);
  capture_row_ = bands_->AddChildView(std::make_unique<CaptureStrip>());
  auto* capture_layout =
      capture_row_->SetLayoutManager(std::make_unique<views::BoxLayout>(
          views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(2, 10),
          8));
  rec_dot_ = capture_row_->AddChildView(std::make_unique<RecDot>());
  capture_layout->SetFlexForView(rec_dot_, 0);
  auto* capture_copy =
      capture_row_->AddChildView(std::make_unique<views::View>());
  capture_layout->SetFlexForView(capture_copy, 1);
  auto* copy_layout =
      capture_copy->SetLayoutManager(std::make_unique<views::BoxLayout>(
          views::BoxLayout::Orientation::kVertical));
  copy_layout->set_main_axis_alignment(
      views::BoxLayout::MainAxisAlignment::kCenter);
  capture_ = capture_copy->AddChildView(std::make_unique<views::Label>());
  capture_->SetTextStyle(views::style::STYLE_EMPHASIZED);
  capture_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  capture_->SetSubpixelRenderingEnabled(false);
  capture_scope_ = capture_copy->AddChildView(std::make_unique<views::Label>());
  capture_scope_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  capture_scope_->SetSubpixelRenderingEnabled(false);
  capture_toggle_ = capture_row_->AddChildView(
      std::make_unique<views::LabelButton>(
          base::BindRepeating(&WheelStripView::OnCaptureToggle,
                              base::Unretained(this)),
          u"Pause"));
  capture_stop_ = capture_row_->AddChildView(
      std::make_unique<views::LabelButton>(
          base::BindRepeating(&WheelStripView::OnCaptureStop,
                              base::Unretained(this)),
          u"Stop"));
  capture_pick_ = capture_row_->AddChildView(
      std::make_unique<views::LabelButton>(
          base::BindRepeating(&WheelStripView::OnCapturePickRegion,
                              base::Unretained(this)),
          u"Region"));
  capture_open_notes_ =
      capture_row_->AddChildView(std::make_unique<views::LabelButton>(
          base::BindRepeating(&WheelStripView::OnCaptureOpenNotes,
                              base::Unretained(this)),
          u"Meeting notes"));
  capture_open_notes_->SetVisible(false);
  capture_pick_->SetVisible(false);
  capture_toggle_->SetVisible(false);
  capture_stop_->SetVisible(false);
  capture_row_->SetPreferredSize(gfx::Size(0, kStatusStripRowDip));
  capture_row_->SetVisible(false);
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
    case WheelStripAction::kReview:
      return u"Review";
    case WheelStripAction::kOpenReview:
      return u"Open approval";
    case WheelStripAction::kOpenRuns:
      return u"Show in Runs";
    case WheelStripAction::kNone:
      return std::u16string();
  }
}

void WheelStripView::SetBands(const WheelStripDecision& decision,
                              const std::u16string& capture_status,
                              const std::u16string& capture_scope,
                              bool live_capture) {
  const bool was_wheel_visible = wheel_row_->GetVisible();
  const bool was_needs_you = StripDriver(decision_) == WheelDriver::kNeedsYou;
  live_capture_ = live_capture;
  SetDecision(decision);
  rec_dot_->SetVisible(live_capture);
  capture_->SetText(capture_status);
  capture_scope_->SetText(capture_scope);
  capture_scope_->SetVisible(!capture_scope.empty());
  capture_row_->SetVisible(!capture_status.empty());
  const bool wheel_band = wheel_row_->GetVisible();
  const bool capture_band = capture_row_->GetVisible();
  const int rows =
      static_cast<int>(wheel_band) + static_cast<int>(capture_band);
  // A running lane can already have a Wheel row when it reaches a stop.
  // That transition still has the needs-you strip's arrival, even though
  // adding the message does not increase the number of rows.
  const bool entered_needs_you = ExistingWheelRowEntersNeedsYou(
      was_wheel_visible, wheel_row_->GetVisible(), was_needs_you,
      StripDriver(decision_) == WheelDriver::kNeedsYou);
  if (rows == row_count_ && !entered_needs_you) {
    return;
  }
  const bool showing_more = rows > row_count_;
  if (rows != row_count_) {
    row_count_ = rows;
    SetPreferredSize(
        gfx::Size(0, StatusStripStackHeight(wheel_band, capture_band)));
  }
  settle_.Stop();
  const base::TimeDelta duration = HandoffDuration();
  if ((showing_more || entered_needs_you) && !duration.is_zero()) {
    SetSettleOffset(StatusStripSettleOffsetDip(0.0, /*still=*/false));
    settle_.SetDuration(duration);
    settle_.Start();
  } else {
    SetSettleOffset(StatusStripSettleOffsetDip(1.0, /*still=*/true));
  }
}

void WheelStripView::SetDecision(const WheelStripDecision& decision) {
  const WheelDriver previous = StripDriver(decision_);
  const bool was_showing = wheel_row_->GetVisible();
  decision_ = decision;
  const WheelDriver current = StripDriver(decision_);
  foreign_notice_->SetVisible(decision_.foreign_control);
  wheel_row_->SetVisible(decision_.foreign_control || !decision_.message.empty());
  message_->SetVisible(!decision_.message.empty());
  const std::u16string next = base::UTF8ToUTF16(decision_.message);
  message_->SetText(next);
  const std::u16string detail = base::UTF8ToUTF16(decision_.detail);
  detail_->SetText(detail);
  detail_->SetVisible(!detail.empty());
  const auto driver =
      decision_.guard || decision_.foreign_control || !wheel_row_->GetVisible()
          ? std::nullopt
          : decision_.driver;
  const bool switch_controls_wheel =
      driver && (decision_.action == WheelStripAction::kTakeOver ||
                 decision_.action == WheelStripAction::kHandBack);
  position_->SetAction(switch_controls_wheel ? ActionLabel() : std::u16string(),
                       switch_controls_wheel && decision_.action_enabled,
                       switch_controls_wheel
                           ? base::UTF8ToUTF16(decision_.disabled_reason)
                           : std::u16string());
  const bool show_button =
      !switch_controls_wheel && decision_.action != WheelStripAction::kNone;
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
  position_->SetDriver(driver, was_showing ? duration : base::TimeDelta());
  if (!was_showing || !wheel_row_->GetVisible() || duration.is_zero()) {
    FinishHandoff();
    return;
  }
  if (previous != current) {
    // Capture the exact hue the row is showing now, at the raw halfway the
    // paint itself uses.
    const WheelDriver visible_driver =
        outgoing_driver_
            ? ShownHandoverHue(handover_.GetCurrentValue(), previous,
                               *outgoing_driver_)
            : previous;
    handover_.Stop();
    if (visible_driver == current) {
      FinishHandoff();
      return;
    }
    outgoing_driver_ = visible_driver;
    wheel_row_->SetWipe(visible_driver, current, 0.0);
    handover_.SetDuration(duration);
    handover_.Start();
  }
  ApplyColors();
}

void WheelStripView::SetMotionLevel(motion::Level level) {
  if (motion_level_ == level) {
    return;
  }
  motion_level_ = level;
  if (HandoffDuration().is_zero()) {
    position_->SetDriver(decision_.guard || decision_.foreign_control ||
                                 !wheel_row_->GetVisible()
                             ? std::nullopt
                             : decision_.driver,
                         base::TimeDelta());
    settle_.Stop();
    SetSettleOffset(0.f);
    FinishHandoff();
  }
}

base::TimeDelta WheelStripView::HandoffDuration() const {
  if (!CanAnimate()) {
    return {};
  }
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

void WheelStripView::SetCaptureControls(bool paused,
                                       base::RepeatingClosure toggle,
                                       base::RepeatingClosure stop) {
  SetCaptureControlsWithLabel(paused, std::move(toggle), std::move(stop), {},
                              {});
}

void WheelStripView::SetCaptureControlsWithLabel(
    bool paused,
    base::RepeatingClosure toggle,
    base::RepeatingClosure stop,
    std::u16string_view toggle_label,
    std::u16string_view stop_label,
    base::RepeatingClosure open_notes,
    bool retry_notes) {
  open_capture_notes_ = std::move(open_notes);
  capture_open_notes_->SetVisible(!open_capture_notes_.is_null());
  capture_open_notes_->SetText(retry_notes ? u"Retry meeting notes"
                                           : u"Meeting notes");
  toggle_capture_ = std::move(toggle);
  stop_capture_ = std::move(stop);
  capture_toggle_->SetText(toggle_label.empty()
                               ? (paused ? u"Resume" : u"Pause")
                               : std::u16string(toggle_label));
  capture_stop_->SetText(stop_label.empty() ? u"Stop"
                                            : std::u16string(stop_label));
  capture_toggle_->SetVisible(!toggle_capture_.is_null());
  capture_stop_->SetVisible(!stop_capture_.is_null());
}

void WheelStripView::OnCaptureToggle() {
  auto callback = toggle_capture_;
  if (callback) {
    callback.Run();
  }
}

void WheelStripView::OnCaptureStop() {
  auto callback = stop_capture_;
  if (callback) {
    callback.Run();
  }
}

void WheelStripView::SetCapturePick(base::RepeatingClosure pick_region) {
  pick_region_ = std::move(pick_region);
  capture_pick_->SetVisible(!pick_region_.is_null());
}

void WheelStripView::OnCapturePickRegion() {
  auto callback = pick_region_;
  if (callback) {
    callback.Run();
  }
}

void WheelStripView::AnnounceCaptureNotesUnavailable() {
  if (capture_row_->GetVisible() && capture_open_notes_->GetVisible()) {
    GetViewAccessibility().AnnounceText(
        u"Could not open meeting notes. Try again.");
  }
}

void WheelStripView::OnCaptureOpenNotes() {
  auto callback = open_capture_notes_;
  if (callback) {
    callback.Run();
  }
}

void WheelStripView::ApplyColors() {
  const ui::ColorProvider* colors = GetColorProvider();
  if (!colors || !message_) {
    return;
  }
  const WheelDriver hue = StripDriver(decision_);
  // The neutral native label ink stays readable on both hues during a wipe.
  const SkColor foreground = colors->GetColor(
      outgoing_driver_ ? ui::kColorLabelForeground
                       : DriverForegroundColorId(hue));
  message_->SetEnabledColor(foreground);
  detail_->SetEnabledColor(foreground);
  button_->SetEnabledTextColors(foreground);
  position_->SetEnabledTextColors(foreground);
  const SkColor capture_background =
      live_capture_ ? colors->GetColor(kColorMagicanDriverRecBackground)
                    : colors->GetColor(ui::kColorWindowBackground);
  const SkColor capture_ink =
      live_capture_ ? colors->GetColor(kColorMagicanDriverRecForeground)
                    : colors->GetColor(ui::kColorLabelForeground);
  capture_row_->SetBackground(
      views::CreateSolidBackground(capture_background));
  capture_->SetBackgroundColor(capture_background);
  capture_->SetEnabledColor(capture_ink);
  capture_scope_->SetBackgroundColor(capture_background);
  capture_scope_->SetEnabledColor(capture_ink);
  capture_toggle_->SetEnabledTextColors(capture_ink);
  capture_stop_->SetEnabledTextColors(capture_ink);
  capture_pick_->SetEnabledTextColors(capture_ink);
  capture_open_notes_->SetEnabledTextColors(capture_ink);
}

void WheelStripView::OnThemeChanged() {
  views::View::OnThemeChanged();
  ApplyColors();
}

bool WheelStripView::CanAnimate() const {
  const auto* widget = GetWidget();
  return IsDrawn() && widget && widget->IsVisible() && !widget->IsMinimized();
}

void WheelStripView::VisibilityChanged(views::View* starting_from,
                                       bool is_visible) {
  views::View::VisibilityChanged(starting_from, is_visible);
  if (!is_visible) {
    StopMotion();
  }
}

void WheelStripView::AnimationProgressed(const gfx::Animation* animation) {
  // Widget minimization may not change the view flags immediately.
  if (!CanAnimate()) {
    StopMotion();
    return;
  }
  if (animation == &settle_) {
    SetSettleOffset(StatusStripSettleOffsetDip(
        animation->GetCurrentValue(), /*still=*/false));
  } else if (animation == &handover_ && outgoing_driver_) {
    // Send raw clock progress; the row uses the shared settle easing.
    wheel_row_->SetWipe(*outgoing_driver_, StripDriver(decision_),
                        animation->GetCurrentValue());
  }
}

void WheelStripView::AnimationEnded(const gfx::Animation* animation) {
  if (animation == &settle_) {
    SetSettleOffset(0.f);
  } else if (animation == &handover_) {
    FinishHandoff();
  }
}

void WheelStripView::StopMotion() {
  settle_.Stop();
  SetSettleOffset(0.f);
  FinishHandoff();
}

void WheelStripView::FinishHandoff() {
  handover_.Stop();
  outgoing_driver_.reset();
  const WheelDriver current = StripDriver(decision_);
  wheel_row_->SetWipe(current, current, 1.0);
  ApplyColors();
}

void WheelStripView::SetSettleOffset(float y) {
  gfx::Transform transform;
  transform.Translate(0.f, y);
  bands_->SetTransform(transform);
}

BEGIN_METADATA(WheelStripView)
END_METADATA

}  // namespace magican::wheel
