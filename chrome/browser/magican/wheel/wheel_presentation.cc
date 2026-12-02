// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_presentation.h"

#include <algorithm>
#include <string>

#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/location.h"
#include "base/no_destructor.h"
#include "base/notreached.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/performance_manager/public/user_tuning/battery_saver_mode_manager.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/grit/generated_resources.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/widget/widget.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/color/color_provider.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/font.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect_conversions.h"
#include "ui/gfx/text_utils.h"

namespace magican::wheel {

namespace {

// The chip (design-language.html .drv): an 18px pill, a 7px dot, a 10px
// semibold label.
constexpr int kChipHeight = 18;
constexpr float kDotLeft = 4;
constexpr float kDotRadius = 3.5f;
constexpr float kDotGap = 4;
constexpr float kLabelRight = 6;

// The halo ring sits 3px outside its shape, 1.5px wide
// (motion-and-delight.html .drv.needs::after).
constexpr float kHaloInset = 3;
constexpr float kHaloStroke = 1.5f;

// The compact form on a narrow tab's top edge.
constexpr float kCompactY = 5;
constexpr float kCompactRadius = 2.5f;
constexpr float kCompactHaloInset = 1.5f;

const gfx::FontList& ChipFont() {
  static const base::NoDestructor<gfx::FontList> font(
      gfx::FontList().DeriveWithSizeDelta(-3).DeriveWithWeight(
          gfx::Font::Weight::SEMIBOLD));
  return *font;
}

int ChipWidthFor(WheelDriver driver) {
  const int label = gfx::GetStringWidth(
      l10n_util::GetStringUTF16(DriverChipLabelId(driver)), ChipFont());
  return static_cast<int>(kDotLeft + 2 * kDotRadius + kDotGap + kLabelRight) +
         label;
}

// The halo's still state: under reduced motion, and under battery saver
// (motion-and-delight.html, "Budget"), it is a solid ring with no loop.
bool HaloIsStill() {
  if (gfx::Animation::PrefersReducedMotion()) {
    return true;
  }
  using performance_manager::user_tuning::BatterySaverModeManager;
  return BatterySaverModeManager::HasInstance() &&
         BatterySaverModeManager::GetInstance()->IsBatterySaverActive();
}

SkColor WithOpacity(SkColor color, float opacity) {
  const float alpha =
      SkColorGetA(color) * std::clamp(opacity, 0.0f, 1.0f) + 0.5f;
  return SkColorSetA(color, static_cast<U8CPU>(alpha));
}

}  // namespace

int DriverLabelId(WheelDriver driver) {
  switch (driver) {
    case WheelDriver::kYou:
      return IDS_MAGICAN_WHEEL_YOU;
    case WheelDriver::kMagican:
      return IDS_MAGICAN_WHEEL_MAGICAN;
    case WheelDriver::kNeedsYou:
      return IDS_MAGICAN_WHEEL_NEEDS_YOU;
  }
  NOTREACHED();
}

int DriverChipLabelId(WheelDriver driver) {
  switch (driver) {
    case WheelDriver::kYou:
      return IDS_MAGICAN_WHEEL_CHIP_YOU;
    case WheelDriver::kMagican:
      return IDS_MAGICAN_WHEEL_CHIP_MAGICAN;
    case WheelDriver::kNeedsYou:
      return IDS_MAGICAN_WHEEL_CHIP_NEEDS_YOU;
  }
  NOTREACHED();
}

ui::ColorId DriverHueColorId(WheelDriver driver) {
  switch (driver) {
    case WheelDriver::kYou:
      return kColorMagicanDriverYou;
    case WheelDriver::kMagican:
      return kColorMagicanDriverAgent;
    case WheelDriver::kNeedsYou:
      return kColorMagicanDriverNeedsYou;
  }
  NOTREACHED();
}

ui::ColorId DriverBackgroundColorId(WheelDriver driver) {
  switch (driver) {
    case WheelDriver::kYou:
      return kColorMagicanDriverYouBackground;
    case WheelDriver::kMagican:
      return kColorMagicanDriverAgentBackground;
    case WheelDriver::kNeedsYou:
      return kColorMagicanDriverNeedsYouBackground;
  }
  NOTREACHED();
}

ui::ColorId DriverForegroundColorId(WheelDriver driver) {
  switch (driver) {
    case WheelDriver::kYou:
      return kColorMagicanDriverYouForeground;
    case WheelDriver::kMagican:
      return kColorMagicanDriverAgentForeground;
    case WheelDriver::kNeedsYou:
      return kColorMagicanDriverNeedsYouForeground;
  }
  NOTREACHED();
}

WheelChipView::WheelChipView() {
  SetCanProcessEventsWithinSubtree(false);
  GetViewAccessibility().SetIsIgnored(true);
  SetVisible(false);
  handover_.SetDuration(motion::kDurHandoff);
  halo_.SetDuration(motion::kDurHalo);
}

WheelChipView::~WheelChipView() = default;

void WheelChipView::SetDriver(std::optional<WheelDriver> driver) {
  if (driver == driver_) {
    return;
  }
  const std::optional<WheelDriver> old = driver_;
  const int old_width = chip_width_;
  driver_ = driver;
  chip_width_ = driver_ ? ChipWidthFor(*driver_) : 0;
  handover_.Stop();
  previous_driver_.reset();
  // A cleared chip leaves at once; the host reclaims its space. Otherwise the
  // new driver fades in over the old one, or snaps under reduced motion.
  if (driver_ && !motion::Dur(motion::kDurHandoff).is_zero()) {
    previous_driver_ = old;
    previous_chip_width_ = old_width;
    handover_.Start();
  }
  UpdateHalo();
  RepaintHost();
}

std::optional<gfx::Rect> WheelChipView::PlaceAfterTitle(
    int host_width,
    int host_height,
    int title_left,
    int& title_right) const {
  if (!driver_ || host_width < kMinTabWidth || host_height < kChipHeight) {
    return std::nullopt;
  }
  const int chip_width = GetChipWidth();
  const int chip_left = title_right - chip_width;
  if (chip_left - kTitleGap - title_left < kMinTitleWidth) {
    return std::nullopt;
  }
  title_right = chip_left - kTitleGap;
  return gfx::Rect(chip_left - kHaloMargin, 0, chip_width + 2 * kHaloMargin,
                   host_height);
}

void WheelChipView::PaintCompactBadge(gfx::Canvas& canvas,
                                      int host_width,
                                      bool has_foreign_devtools,
                                      SkColor foreground) const {
  const bool show_driver = driver_ && !GetVisible();
  if ((!show_driver && !has_foreign_devtools) || host_width < 8) {
    return;
  }
  const float center_x = host_width / 2.0f;
  const bool show_both =
      show_driver && has_foreign_devtools && host_width >= 14;
  if (show_driver && (show_both || !has_foreign_devtools)) {
    // The dot leads, on the reading side.
    const float lead = base::i18n::IsRTL() ? 3.5f : -3.5f;
    const gfx::PointF center(show_both ? center_x + lead : center_x,
                             kCompactY);
    const float t = HandoverProgress();
    if (previous_driver_ && t < 1) {
      PaintDot(canvas, *previous_driver_, center, 1 - t);
    }
    PaintDot(canvas, *driver_, center, t);
    if (*driver_ == WheelDriver::kNeedsYou) {
      PaintHalo(canvas,
                gfx::RectF(center.x() - kCompactRadius,
                           center.y() - kCompactRadius, 2 * kCompactRadius,
                           2 * kCompactRadius),
                kCompactHaloInset);
    }
  }
  if (has_foreign_devtools) {
    const float trail = base::i18n::IsRTL() ? -3.5f : 3.5f;
    const float foreign_x = show_both ? center_x + trail : center_x;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(foreground);
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(1.0f);
    canvas.DrawRect(gfx::RectF(foreign_x - 2, kCompactY - 2, 4, 4), flags);
  }
}

void WheelChipView::OnPaint(gfx::Canvas* canvas) {
  if (!driver_) {
    return;
  }
  const gfx::RectF chip = ChipRect(GetChipWidth());
  const float t = HandoverProgress();
  if (previous_driver_ && t < 1) {
    // The old chip keeps its own width, aligned with the new one on the
    // side away from the title (the right, or the left in RTL, where this
    // view is mirrored).
    gfx::RectF previous = ChipRect(previous_chip_width_);
    if (!base::i18n::IsRTL()) {
      previous.set_x(chip.right() - previous_chip_width_);
    }
    PaintChip(*canvas, *previous_driver_, previous, 1 - t);
  }
  PaintChip(*canvas, *driver_, chip, t);
  if (*driver_ == WheelDriver::kNeedsYou) {
    PaintHalo(*canvas, chip, kHaloInset);
  }
}

void WheelChipView::OnThemeChanged() {
  views::View::OnThemeChanged();
  SchedulePaint();
}

void WheelChipView::AddedToWidget() {
  UpdateHalo();
}

void WheelChipView::RemovedFromWidget() {
  // No frames for a chip nobody can see.
  halo_pause_.Stop();
  halo_.Stop();
}

void WheelChipView::AnimationProgressed(const gfx::Animation* animation) {
  if (animation == &halo_ && HaloIsStill()) {
    // Reduced motion or battery saver came on mid-pulse: show the still and
    // look again later.
    halo_.Stop();
    StartHaloPulse();
    return;
  }
  // A shown chip and its halo stay inside this view; only the compact dot
  // needs the host repainted.
  if (GetVisible()) {
    SchedulePaint();
  } else {
    RepaintHost();
  }
}

void WheelChipView::AnimationEnded(const gfx::Animation* animation) {
  RepaintHost();
  if (animation == &handover_) {
    previous_driver_.reset();
    return;
  }
  if (animation != &halo_ || driver_ != WheelDriver::kNeedsYou ||
      !GetWidget()) {
    return;
  }
  if (base::TimeTicks::Now() - needs_you_since_ >= motion::kHaloSlowAfter) {
    // Slowed: one pulse, then still for the rest of kHaloSlowPeriods.
    halo_pause_.Start(FROM_HERE,
                      motion::kDurHalo * (motion::kHaloSlowPeriods - 1),
                      base::BindOnce(&WheelChipView::StartHaloPulse,
                                     base::Unretained(this)));
    return;
  }
  StartHaloPulse();
}

gfx::RectF WheelChipView::ChipRect(int chip_width) const {
  return gfx::RectF(kHaloMargin, (height() - kChipHeight) / 2.0f, chip_width,
                    kChipHeight);
}

float WheelChipView::HandoverProgress() const {
  return handover_.is_animating()
             ? static_cast<float>(
                   motion::EaseSettle(handover_.GetCurrentValue()))
             : 1.0f;
}

void WheelChipView::PaintChip(gfx::Canvas& canvas,
                              WheelDriver driver,
                              const gfx::RectF& chip,
                              float opacity) const {
  const ui::ColorProvider* colors = GetColorProvider();
  if (!colors || opacity <= 0) {
    return;
  }
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(
      WithOpacity(colors->GetColor(DriverBackgroundColorId(driver)), opacity));
  canvas.DrawRoundRect(chip, chip.height() / 2, flags);

  const SkColor label_color =
      WithOpacity(colors->GetColor(DriverForegroundColorId(driver)), opacity);
  flags.setColor(label_color);
  // The dot leads the label: on the left, or on the right in RTL.
  const bool rtl = base::i18n::IsRTL();
  const float dot_x = rtl ? chip.right() - kDotLeft - kDotRadius
                          : chip.x() + kDotLeft + kDotRadius;
  canvas.DrawCircle(gfx::PointF(dot_x, chip.CenterPoint().y()), kDotRadius,
                    flags);
  const float label_left =
      rtl ? chip.x() + kLabelRight
          : chip.x() + kDotLeft + 2 * kDotRadius + kDotGap;
  const float label_right =
      rtl ? chip.right() - kDotLeft - 2 * kDotRadius - kDotGap
          : chip.right() - kLabelRight;
  canvas.DrawStringRectWithFlags(
      l10n_util::GetStringUTF16(DriverChipLabelId(driver)), ChipFont(),
      label_color,
      gfx::ToEnclosingRect(gfx::RectF(label_left, chip.y(),
                                      label_right - label_left,
                                      chip.height())),
      gfx::Canvas::NO_SUBPIXEL_RENDERING);
}

void WheelChipView::PaintDot(gfx::Canvas& canvas,
                             WheelDriver driver,
                             const gfx::PointF& center,
                             float opacity) const {
  const ui::ColorProvider* colors = GetColorProvider();
  if (!colors || opacity <= 0) {
    return;
  }
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(
      WithOpacity(colors->GetColor(DriverForegroundColorId(driver)), opacity));
  // You stays a ring, so the dot is not told apart by colour alone.
  if (driver == WheelDriver::kYou) {
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(1.0f);
  }
  canvas.DrawCircle(center, kCompactRadius, flags);
}

void WheelChipView::PaintHalo(gfx::Canvas& canvas,
                              const gfx::RectF& shape,
                              float inset) const {
  const ui::ColorProvider* colors = GetColorProvider();
  if (!colors) {
    return;
  }
  gfx::RectF ring = shape;
  ring.Inset(-inset);
  float opacity = 1;
  if (!HaloIsStill()) {
    // Between slowed pulses there is no ring and no frame.
    if (!halo_.is_animating()) {
      return;
    }
    // From scale(.94) at .85 opacity to scale(1.3, 1.6) at 0, settling.
    const float p =
        static_cast<float>(motion::EaseSettle(halo_.GetCurrentValue()));
    const gfx::PointF center = ring.CenterPoint();
    const float width = ring.width() * (0.94f + 0.36f * p);
    const float height = ring.height() * (0.94f + 0.66f * p);
    ring = gfx::RectF(center.x() - width / 2, center.y() - height / 2, width,
                      height);
    opacity = 0.85f * (1 - p);
  }
  // Reduced motion or battery saver: the still is a solid ring.
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(kHaloStroke);
  flags.setColor(
      WithOpacity(colors->GetColor(kColorMagicanDriverNeedsYou), opacity));
  canvas.DrawRoundRect(ring, std::min(ring.width(), ring.height()) / 2, flags);
}

void WheelChipView::UpdateHalo() {
  halo_pause_.Stop();
  if (driver_ != WheelDriver::kNeedsYou) {
    halo_.Stop();
    needs_you_since_ = base::TimeTicks();
    return;
  }
  if (needs_you_since_.is_null()) {
    needs_you_since_ = base::TimeTicks::Now();
  }
  if (!GetWidget()) {
    halo_.Stop();
    return;
  }
  StartHaloPulse();
}

void WheelChipView::StartHaloPulse() {
  views::Widget* widget = GetWidget();
  if (driver_ != WheelDriver::kNeedsYou || !widget) {
    return;
  }
  // No loop under reduced motion or battery saver, or while the window is
  // hidden or minimized: no frames, only a timer that looks again a few
  // periods later, so the loop comes back when the reason ends.
  if (HaloIsStill() || !widget->IsVisible() || widget->IsMinimized()) {
    halo_.Stop();
    halo_pause_.Start(FROM_HERE,
                      motion::kDurHalo * motion::kHaloSlowPeriods,
                      base::BindOnce(&WheelChipView::StartHaloPulse,
                                     base::Unretained(this)));
    // The still ring, if that is the reason, shows without waiting.
    RepaintHost();
    return;
  }
  // Start() does nothing while a pulse is running.
  halo_.Start();
}

void WheelChipView::RepaintHost() {
  // The host paints the compact form, and repainting it repaints this view.
  if (parent()) {
    parent()->SchedulePaint();
  } else {
    SchedulePaint();
  }
}

BEGIN_METADATA(WheelChipView)
END_METADATA

}  // namespace magican::wheel
