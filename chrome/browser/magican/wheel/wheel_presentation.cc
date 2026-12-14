// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_presentation.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/location.h"
#include "base/memory/ref_counted.h"
#include "base/no_destructor.h"
#include "base/notreached.h"
#include "cc/paint/paint_canvas.h"
#include "cc/paint/paint_flags.h"
#include "cc/paint/path_effect.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/magican/wheel/window_occlusion_watcher.h"
#include "chrome/browser/profiles/profile.h"
#include "content/public/browser/web_contents.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/grit/generated_resources.h"
#include "components/tabs/public/tab_interface.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "third_party/skia/include/core/SkRect.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/color/color_provider.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/animation/animation_container.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/font.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect_conversions.h"
#include "ui/gfx/scoped_canvas.h"
#include "ui/gfx/text_utils.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/border.h"
#include "ui/views/controls/label.h"
#include "ui/views/widget/widget.h"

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
// Needs you's compact mark is a diamond, so it differs from Magican's dot by
// shape as well as colour, whether or not the halo is showing.
constexpr float kCompactDiamondHalf = 3.25f;
// A host narrower than this paints no compact form.
constexpr int kMinCompactHostWidth = 8;

// Run finished fits one --dur-handoff frame (motion-and-delight.html, "Run
// finished": "len: frame --dur-handoff"). Its demo's proportions: the ring
// closes over 500 of 800 ms, and the check draws from 450 ms to the end.
constexpr double kDoneRingEnd = 0.625;
constexpr double kDoneCheckStart = 0.5625;
// The badge check's length: (-2, 0) to (-0.5, 1.5) to (2.5, -1.5).
constexpr float kDoneCheckLength = 6.37f;

const gfx::FontList& ChipFont() {
  static const base::NoDestructor<gfx::FontList> font(
      gfx::FontList().DeriveWithSizeDelta(-3).DeriveWithWeight(
          gfx::Font::Weight::SEMIBOLD));
  return *font;
}

constexpr char16_t kRecordingLabel[] = u"REC";

int ChipWidthFor(const std::u16string& text) {
  const int label = gfx::GetStringWidth(text, ChipFont());
  return static_cast<int>(kDotLeft + 2 * kDotRadius + kDotGap + kLabelRight) +
         label;
}

std::u16string PurposeChipLabel(TabPurposeLabel purpose) {
  switch (purpose) {
    case TabPurposeLabel::kTeach:
      return l10n_util::GetStringUTF16(IDS_MAGICAN_WHEEL_CHIP_TEACH);
    case TabPurposeLabel::kThread:
      return l10n_util::GetStringUTF16(IDS_MAGICAN_WHEEL_CHIP_THREAD);
  }
  NOTREACHED();
}

SkColor WithOpacity(SkColor color, float opacity) {
  const float alpha =
      SkColorGetA(color) * std::clamp(opacity, 0.0f, 1.0f) + 0.5f;
  return SkColorSetA(color, static_cast<U8CPU>(alpha));
}

}  // namespace

void UseWheelHandoffClock(gfx::Animation& animation) {
  // Views on the browser UI sequence share the clock. Each still owns its
  // duration, driver state and interruption behavior.
  static const base::NoDestructor<scoped_refptr<gfx::AnimationContainer>> clock(
      base::MakeRefCounted<gfx::AnimationContainer>());
  animation.SetContainer(clock->get());
}

int DriverLabelId(WheelDriver driver) {
  switch (driver) {
    case WheelDriver::kYou:
      return IDS_MAGICAN_WHEEL_YOU;
    case WheelDriver::kMagican:
      return IDS_MAGICAN_WHEEL_MAGICAN;
    case WheelDriver::kNeedsYou:
      return IDS_MAGICAN_WHEEL_NEEDS_YOU;
    case WheelDriver::kPeer:
      return IDS_MAGICAN_WHEEL_PEER;
  }
  NOTREACHED();
}

std::u16string DriverLabelText(WheelDriver driver, bool tutor) {
  if (driver == WheelDriver::kMagican && tutor) {
    return u"Tutor";
  }
  return l10n_util::GetStringUTF16(DriverLabelId(driver));
}

int DriverChipLabelId(WheelDriver driver) {
  switch (driver) {
    case WheelDriver::kYou:
      return IDS_MAGICAN_WHEEL_CHIP_YOU;
    case WheelDriver::kMagican:
      return IDS_MAGICAN_WHEEL_CHIP_MAGICAN;
    case WheelDriver::kNeedsYou:
      return IDS_MAGICAN_WHEEL_CHIP_NEEDS_YOU;
    case WheelDriver::kPeer:
      return IDS_MAGICAN_WHEEL_CHIP_PEER;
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
    case WheelDriver::kPeer:
      return kColorMagicanDriverPeer;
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
    case WheelDriver::kPeer:
      return kColorMagicanDriverPeerBackground;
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
    case WheelDriver::kPeer:
      return kColorMagicanDriverPeerForeground;
  }
  NOTREACHED();
}

void PaintTabTray(gfx::Canvas& canvas,
                  const gfx::Rect& bounds,
                  const ui::ColorProvider& colors) {
  const SkColor plum = colors.GetColor(DriverHueColorId(WheelDriver::kMagican));
  cc::PaintFlags paint;
  paint.setAntiAlias(true);
  paint.setColor(SkColorSetA(plum, 23));
  canvas.DrawRoundRect(bounds, 10, paint);
  paint.setColor(SkColorSetA(plum, 79));
  paint.setStyle(cc::PaintFlags::kStroke_Style);
  canvas.DrawRoundRect(bounds, 10, paint);
}

void WheelChipView::PaintTabOwnership(gfx::Canvas& canvas,
                                      const tabs::TabInterface& tab,
                                      const gfx::Rect& tab_bounds,
                                      const gfx::Rect& favicon_bounds,
                                      const ui::ColorProvider& colors) const {
  constexpr SkColor kMint = SkColorSetRGB(0x29, 0x91, 0x70);
  cc::PaintFlags paint;
  paint.setAntiAlias(true);
  if (tab.IsMagicanTabHandOffShowing()) {
    paint.setColor(SkColorSetA(kMint, 0x36));
    canvas.DrawRoundRect(tab_bounds, 10, paint);
  }
  paint.setStyle(cc::PaintFlags::kStroke_Style);
  paint.setStrokeWidth(1.5f);
  const bool owned = tab.IsMagicanOwned();
  const bool done = owned && tab.IsMagicanTabFinished() && !driver_;
  // Run finished: 1 once settled. The ring closes, then the check draws.
  const float ring = done ? DoneDrawPhase(0, kDoneRingEnd) : 1.0f;
  const float check = done ? DoneDrawPhase(kDoneCheckStart, 1) : 1.0f;
  const SkColor agent_hue =
      colors.GetColor(DriverHueColorId(WheelDriver::kMagican));
  const SkColor done_hue = colors.GetColor(kColorMagicanDriverDone);
  const auto paint_ownership = [&](const gfx::RectF& area,
                                   base::FunctionRef<void()> draw) {
    if (driver_) {
      PaintDriverWipe(canvas, area, [&](WheelDriver band_driver, int) {
        paint.setColor(colors.GetColor(DriverHueColorId(band_driver)));
        draw();
      });
      return;
    }
    // The outline fades to Done blue while the ring closes.
    paint.setColor(done ? color_utils::AlphaBlend(done_hue, agent_hue, ring)
                        : agent_hue);
    draw();
  };
  if ((owned || driver_ == WheelDriver::kMagican) && tab_bounds.width() > 10) {
    gfx::Rect outline = tab_bounds;
    outline.Inset(gfx::Insets::TLBR(3, 4, 2, 4));
    if (!tab.IsActivated()) {
      constexpr float kDash[] = {3.f, 3.f};
      paint.setPathEffect(cc::PathEffect::MakeDash(kDash, 2, 0.f));
    }
    // Include the stroke outside the outline in the clipped wipe area.
    paint_ownership(gfx::RectF(outline.x() - 1, outline.y() - 1,
                               outline.width() + 2, outline.height() + 2),
                    [&] { canvas.DrawRoundRect(outline, 9, paint); });
    paint.setPathEffect(nullptr);
  }
  if (owned && !favicon_bounds.IsEmpty()) {
    const gfx::Point center = favicon_bounds.CenterPoint();
    if (done && ring < 1) {
      // Done blue closes the agent ring from the top, clockwise in reading
      // order (LaneRing.svelte's arc), as two arcs that never overlap.
      const SkRect oval = SkRect::MakeLTRB(center.x() - 10, center.y() - 10,
                                           center.x() + 10, center.y() + 10);
      const float sweep = 360 * ring * (base::i18n::IsRTL() ? -1 : 1);
      paint.setColor(done_hue);
      canvas.sk_canvas()->drawArc(oval, -90, sweep, paint);
      paint.setColor(agent_hue);
      canvas.sk_canvas()->drawArc(oval, -90 + sweep,
                                  (sweep < 0 ? -360 : 360) - sweep, paint);
    } else {
      paint_ownership(gfx::RectF(center.x() - 11, center.y() - 11, 22, 22),
                      [&] { canvas.DrawCircle(center, 10, paint); });
    }
    const gfx::Point badge(
        center.x() + (base::i18n::IsRTL() ? -8 : 8), center.y() + 7);
    if (done && check > 0 &&
        tab_bounds.Contains(gfx::Rect(badge.x() - 4, badge.y() - 4, 8, 8))) {
      paint.setStyle(cc::PaintFlags::kFill_Style);
      paint.setColor(WithOpacity(
          colors.GetColor(kColorMagicanDriverDoneBackground), check));
      canvas.DrawCircle(gfx::PointF(badge), 4, paint);
      paint.setStyle(cc::PaintFlags::kStroke_Style);
      paint.setStrokeWidth(1);
      paint.setColor(colors.GetColor(kColorMagicanDriverDoneForeground));
      if (check < 1) {
        // The check draws from its short stroke to its tip.
        const float dash[] = {kDoneCheckLength * check, kDoneCheckLength};
        paint.setPathEffect(cc::PathEffect::MakeDash(dash, 2, 0.f));
      }
      SkPathBuilder check_mark;
      check_mark.moveTo(badge.x() - 2, badge.y())
          .lineTo(badge.x() - 0.5f, badge.y() + 1.5f)
          .lineTo(badge.x() + 2.5f, badge.y() - 1.5f);
      canvas.DrawPath(check_mark.detach(), paint);
      paint.setPathEffect(nullptr);
    }
  }
}

void PaintTabCaptureMark(gfx::Canvas& canvas,
                         const gfx::Rect& favicon_bounds,
                         const ui::ColorProvider& colors) {
  if (favicon_bounds.IsEmpty()) {
    return;
  }
  // The top leading edge is separate from the bottom trailing Done check.
  const int x = base::i18n::IsRTL() ? favicon_bounds.right()
                                  : favicon_bounds.x();
  const gfx::PointF mark(x, favicon_bounds.y() + 2);
  cc::PaintFlags paint;
  paint.setAntiAlias(true);
  paint.setColor(colors.GetColor(kColorMagicanDriverRecBackground));
  canvas.DrawCircle(mark, 4, paint);
  paint.setColor(colors.GetColor(kColorMagicanDriverRecForeground));
  canvas.DrawCircle(mark, 2, paint);
}

TabTrayButton::TabTrayButton(PressedCallback callback,
                             const std::u16string& text)
    : LabelButton(std::move(callback), text) {
  label()->SetSubpixelRenderingEnabled(false);
  SetHorizontalAlignment(gfx::ALIGN_LEFT);
}

TabTrayButton::~TabTrayButton() = default;

void TabTrayButton::SetMarks(std::vector<TabTrayMark> marks, bool motion) {
  if (marks.size() > 5) {
    const bool hidden_need =
        std::ranges::find(marks, TabTrayMark::kNeedsYou) != marks.end();
    marks.resize(5);
    if (hidden_need &&
        std::ranges::find(marks, TabTrayMark::kNeedsYou) == marks.end()) {
      marks.back() = TabTrayMark::kNeedsYou;
    }
  }
  if (marks_ == marks && motion_ == motion) {
    return;
  }
  const bool size_changed = marks_.size() != marks.size();
  marks_ = std::move(marks);
  motion_ = motion;
  if (size_changed) {
    SetBorder(views::CreateEmptyBorder(
        gfx::Insets::TLBR(2, 8, 2, 8 + 9 * static_cast<int>(marks_.size()))));
  }
  UpdatePulse();
  SchedulePaint();
}

void TabTrayButton::UpdatePulse() {
  const bool needs_you =
      std::ranges::find(marks_, TabTrayMark::kNeedsYou) != marks_.end();
  if (!needs_you || !motion_ || !IsDrawn() ||
      gfx::Animation::PrefersReducedMotion()) {
    pulse_timer_.Stop();
    pulse_ = false;
    return;
  }
  if (!pulse_timer_.IsRunning()) {
    pulse_timer_.Start(FROM_HERE, motion::kDurHalo / 2,
                       base::BindRepeating(
                           [](TabTrayButton* button) {
                             button->pulse_ = !button->pulse_;
                             button->SchedulePaint();
                           },
                           base::Unretained(this)));
  }
}

void TabTrayButton::VisibilityChanged(views::View* starting_from,
                                      bool is_visible) {
  LabelButton::VisibilityChanged(starting_from, is_visible);
  UpdatePulse();
}

void TabTrayButton::PaintButtonContents(gfx::Canvas* canvas) {
  // Button::OnPaint is final; it paints the background and border first.
  const auto* colors = GetColorProvider();
  if (!colors) {
    return;
  }
  cc::PaintFlags dot;
  dot.setAntiAlias(true);
  const int visible = std::min(static_cast<int>(marks_.size()),
                               std::max(0, (width() - 28) / 9));
  for (int i = 0; i < visible; ++i) {
    const auto mark = marks_[i];
    const bool needs_you = mark == TabTrayMark::kNeedsYou;
    const auto hue = mark == TabTrayMark::kDone
                         ? kColorMagicanDriverDone
                         : DriverHueColorId(needs_you ? WheelDriver::kNeedsYou
                                                      : WheelDriver::kMagican);
    dot.setColor(colors->GetColor(hue));
    const int x = GetMirroredXInView(width() - 10 - 9 * (visible - i - 1));
    canvas->DrawCircle(gfx::Point(x, height() / 2), pulse_ && needs_you ? 4 : 3,
                       dot);
  }
}

BEGIN_METADATA(TabTrayButton)
END_METADATA

WheelChipView::WheelChipView() {
  SetCanProcessEventsWithinSubtree(false);
  GetViewAccessibility().SetIsIgnored(true);
  SetVisible(false);
  UseWheelHandoffClock(handover_);
  handover_.SetDuration(HandoffDuration());
  UseWheelHandoffClock(done_draw_);
  // The halo keep token stays kDurHalo. Still is a pose, not a shorter loop.
  halo_.SetDuration(motion::kDurHalo);
}

WheelChipView::~WheelChipView() = default;

void WheelChipView::SetTab(tabs::TabInterface* tab) {
  occlusion_.reset();
  if (motion_pref_changes_.prefs()) {
    motion_pref_changes_.Reset();
  }
  if (tab && tab->GetContents()) {
    auto* profile = Profile::FromBrowserContext(
        tab->GetContents()->GetBrowserContext());
    if (profile && profile->GetPrefs()->FindPreference(theme::kThemeMotionPref)) {
      motion_pref_changes_.Init(profile->GetPrefs());
      motion_pref_changes_.Add(
          theme::kThemeMotionPref,
          base::BindRepeating(&WheelChipView::RefreshMotionPreference,
                              base::Unretained(this)));
      RefreshMotionPreference();
    }
  }
  if (tab) {
    // Unretained: this view owns the watcher.
    occlusion_ = std::make_unique<WindowOcclusionWatcher>(
        *tab, base::BindRepeating(&WheelChipView::StartHaloPulse,
                                  base::Unretained(this)));
  }
}

void WheelChipView::RefreshMotionPreference() {
  if (motion_pref_changes_.prefs()) {
    SetMotionLevel(motion::MotionLevelFor(motion_pref_changes_.prefs()));
  }
}

void WheelChipView::SetDriver(std::optional<WheelDriver> driver) {
  const bool was_done = IsDone();
  if (driver == driver_) {
    return;
  }
  // The raw halfway of a running handover decides which hue the chip is
  // showing right now; capture it before the animation stops.
  const double raw_progress = handover_.GetCurrentValue();
  handover_.Stop();
  const base::TimeDelta duration = HandoffDuration();
  if (driver_ && driver && duration.is_positive()) {
    // The hue changes once, halfway: retarget from the exact hue on the
    // chip now — the running handover's incoming driver past its own raw
    // halfway, else its pre-handover hue. A stale band tail would make
    // the chip revert before the second handoff reaches halfway.
    const WheelDriver shown = outgoing_bands_.empty()
                                  ? *driver_
                                  : ShownHandoverHue(raw_progress, *driver_,
                                                     outgoing_bands_.back().driver);
    outgoing_bands_.assign(1, {shown, chip_width_, kHandoffSteps});
    wipe_width_ = std::max({wipe_width_, WidthFor(shown)});
  } else {
    outgoing_bands_.clear();
  }
  driver_ = driver;
  chip_width_ = driver_ ? WidthFor(*driver_) : 0;
  if (!outgoing_bands_.empty()) {
    handover_.SetDuration(duration);
    handover_.Start();
  }
  // A finished tab's last driver clearing is its edge into Done. It draws
  // only if no earlier edge spent the finish. A new driver ends the draw.
  UpdateDoneDraw(was_done);
  UpdateHalo();
  RepaintHost();
}

void WheelChipView::SetFinished(bool finished,
                                std::string_view execution_id,
                                bool animate) {
  if (finished == finished_) {
    return;
  }
  const bool was_done = IsDone();
  finished_ = finished;
  // Once per run: a finish with no id, or a repeat of the run this chip
  // already drew or settled, paints Done settled. A live finish of a new run
  // may draw at its first edge into Done. A seeded one counts as settled.
  pending_execution_id_.clear();
  if (finished && !execution_id.empty() &&
      execution_id != drawn_execution_id_) {
    if (animate) {
      pending_execution_id_ = std::string(execution_id);
    } else {
      drawn_execution_id_ = std::string(execution_id);
    }
  }
  UpdateDoneDraw(was_done);
  RepaintHost();
}

void WheelChipView::UpdateDoneDraw(bool was_done) {
  if (!IsDone()) {
    // Stop() reports a cancel, which does not repaint; the callers do.
    done_draw_.Stop();
    return;
  }
  if (was_done) {
    return;
  }
  // The first edge into Done spends the pending finish, whether it draws or
  // paints settled. A later edge (a driver attaching and clearing again)
  // finds nothing pending and paints settled.
  const bool may_draw = !pending_execution_id_.empty();
  if (may_draw) {
    drawn_execution_id_ = std::move(pending_execution_id_);
    pending_execution_id_.clear();
  }
  const base::TimeDelta duration = HandoffDuration();
  // Only where it can be seen, and never for Still.
  if (!may_draw || !duration.is_positive() || !CanDrawDone()) {
    return;
  }
  done_draw_.SetDuration(duration);
  done_draw_.Start();
}

float WheelChipView::DoneDrawPhase(double start, double end) const {
  if (!done_draw_.is_animating()) {
    return 1.0f;
  }
  const double t = std::clamp(
      (done_draw_.GetCurrentValue() - start) / (end - start), 0.0, 1.0);
  return static_cast<float>(motion::EaseSettle(t));
}

void WheelChipView::SetPurpose(std::optional<TabPurposeLabel> purpose) {
  if (purpose == purpose_) {
    return;
  }
  purpose_ = purpose;
  // A purpose renames You and Magican, so their widths change. An outgoing
  // band keeps the width it was measured with.
  chip_width_ = driver_ ? WidthFor(*driver_) : 0;
  if (!outgoing_bands_.empty()) {
    wipe_width_ = std::max({wipe_width_, WidthFor(WheelDriver::kYou),
                            WidthFor(WheelDriver::kMagican)});
  }
  if (parent()) {
    parent()->InvalidateLayout();
  }
  RepaintHost();
}

void WheelChipView::SetPeerName(const std::u16string& peer_name) {
  if (peer_name == peer_name_) {
    return;
  }
  peer_name_ = peer_name;
  // The peer's name replaces the static Peer label, so the chip's width
  // follows it the way a purpose rename does.
  chip_width_ = driver_ ? WidthFor(*driver_) : 0;
  if (parent()) {
    parent()->InvalidateLayout();
  }
  RepaintHost();
}

void WheelChipView::SetTutor(bool tutor) {
  if (tutor == tutor_) {
    return;
  }
  tutor_ = tutor;
  const int width = driver_ ? WidthFor(*driver_) : 0;
  if (width != chip_width_) {
    chip_width_ = width;
    if (parent()) {
      parent()->InvalidateLayout();
    }
  }
  RepaintHost();
}

void WheelChipView::SetRecording(bool recording) {
  if (recording == recording_) {
    return;
  }
  recording_ = recording;
  chip_width_ = driver_ ? WidthFor(*driver_) : 0;
  if (parent()) {
    parent()->InvalidateLayout();
  }
  RepaintHost();
}

std::u16string WheelChipView::GetLabelForTesting() const {
  if (driver_) {
    return LabelFor(*driver_);
  }
  if (recording_) {
    return kRecordingLabel;
  }
  return purpose_ ? PurposeChipLabel(*purpose_) : std::u16string();
}

void WheelChipView::SetMotionLevel(motion::Level level) {
  if (motion_level_ == level) {
    return;
  }
  motion_level_ = level;
  if (level == motion::Level::kStill && handover_.is_animating()) {
    handover_.Stop();
    FinishHandover();
  }
  if (level == motion::Level::kStill && done_draw_.is_animating()) {
    // Still paints Done at once.
    done_draw_.Stop();
    RepaintHost();
  }
  if (driver_ == WheelDriver::kNeedsYou) {
    UpdateHalo();
  }
}

bool WheelChipView::HaloIsStill() const {
  if (motion_level_) {
    return *motion_level_ == motion::Level::kStill;
  }
  return gfx::Animation::PrefersReducedMotion();
}

base::TimeDelta WheelChipView::HandoffDuration() const {
  return motion_level_
             ? motion::DurationFor(*motion_level_, motion::kDurHandoff)
             : motion::Dur(motion::kDurHandoff);
}

std::optional<gfx::Rect> WheelChipView::PlaceAfterTitle(
    int host_width,
    int host_height,
    int title_left,
    int& title_right) const {
  if ((!driver_ && !recording_ && !purpose_) || host_width < kMinTabWidth ||
      host_height < kChipHeight) {
    return std::nullopt;
  }
  // Keep room for every chip still visible during the wipe.
  const int chip_width = ReservedChipWidth();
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
  if ((!show_driver && !has_foreign_devtools) ||
      host_width < kMinCompactHostWidth) {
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
    const gfx::RectF dot_area(center.x() - kCompactDiamondHalf,
                              center.y() - kCompactDiamondHalf,
                              2 * kCompactDiamondHalf, 2 * kCompactDiamondHalf);
    PaintDriverWipe(canvas, dot_area, [&](WheelDriver driver, int) {
      PaintDot(canvas, driver, center);
    });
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
    // REC, or else the purpose chip.
    if (recording_ || purpose_) {
      PaintChip(*canvas, std::nullopt, ChipRect(ReservedChipWidth()));
    }
    return;
  }
  PaintDriverWipe(*canvas, ChipRect(wipe_width_),
                  [&](WheelDriver driver, int chip_width) {
                    PaintChip(*canvas, driver, ChipRect(chip_width));
                  });
  if (*driver_ == WheelDriver::kNeedsYou) {
    PaintHalo(*canvas, ChipRect(chip_width_), kHaloInset);
  }
}

void WheelChipView::OnThemeChanged() {
  views::View::OnThemeChanged();
  SchedulePaint();
}

void WheelChipView::AddedToWidget() {
  widget_observation_.Reset();
  widget_observation_.Observe(GetWidget());
  UpdateHalo();
}

void WheelChipView::RemovedFromWidget() {
  // No frames for a chip nobody can see.
  widget_observation_.Reset();
  halo_pause_.Stop();
  halo_.Stop();
  done_draw_.Stop();
}

void WheelChipView::VisibilityChanged(views::View* starting_from,
                                      bool is_visible) {
  // The tab, its group or this chip was shown or hidden.
  StartHaloPulse();
}

void WheelChipView::OnWidgetVisibilityChanged(views::Widget* widget,
                                              bool visible) {
  StartHaloPulse();
}

void WheelChipView::OnWidgetVisibilityOnScreenChanged(views::Widget* widget,
                                                      bool visible) {
  // Occluded, on another Space, or back on screen.
  StartHaloPulse();
}

void WheelChipView::OnWidgetDestroying(views::Widget* widget) {
  widget_observation_.Reset();
}

void WheelChipView::AnimationProgressed(const gfx::Animation* animation) {
  if (animation == &handover_) {
    if (!HandoffDuration().is_positive()) {
      handover_.Stop();
      FinishHandover();
    } else {
      // The ownership ring is painted by the tab, even on wide tabs.
      RepaintHost();
    }
    return;
  }
  if (animation == &done_draw_) {
    // Still came on, or the tab went out of sight (hidden, scrolled or
    // clipped out of the strip, its window off screen): paint Done settled.
    if (!HandoffDuration().is_positive() || !CanDrawDone()) {
      done_draw_.Stop();
    }
    // The ring and the check are painted by the tab.
    RepaintHost();
    return;
  }
  if (animation == &halo_ && (HaloIsStill() || !CanAnimateHalo())) {
    // Saved Still or OS reduced motion came on, or the halo went out of
    // sight mid-pulse: stop now and let the one halo path decide.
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
  if (animation == &handover_) {
    FinishHandover();
    return;
  }
  RepaintHost();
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
  // Chips sit on the side away from the title: the right, or the left in
  // RTL, where this view is mirrored. A view reserved for a wider outgoing
  // chip leaves its spare room on the title's side.
  const float x = base::i18n::IsRTL()
                      ? kHaloMargin
                      : width() - kHaloMargin - static_cast<float>(chip_width);
  return gfx::RectF(x, (height() - kChipHeight) / 2.0f, chip_width,
                    kChipHeight);
}

std::u16string WheelChipView::LabelFor(WheelDriver driver) const {
  if (recording_ && driver != WheelDriver::kNeedsYou) {
    return kRecordingLabel;
  }
  // A peer chip names who drives (design-language.html, "Driver chip"): the
  // run's peer origin, never an icon alone. The identity wins over a purpose
  // rename — the driver is the fact the chip exists to carry — and the
  // static label covers a run that arrives without a name.
  if (driver == WheelDriver::kPeer && !peer_name_.empty()) {
    return peer_name_;
  }
  if (driver == WheelDriver::kMagican && tutor_) {
    return DriverLabelText(driver, true);
  }
  if (purpose_ && driver != WheelDriver::kNeedsYou) {
    return PurposeChipLabel(*purpose_);
  }
  return l10n_util::GetStringUTF16(DriverChipLabelId(driver));
}

int WheelChipView::WidthFor(WheelDriver driver) const {
  return ChipWidthFor(LabelFor(driver));
}

int WheelChipView::ReservedChipWidth() const {
  if (!driver_ && recording_) {
    static const int recording_width = ChipWidthFor(kRecordingLabel);
    return recording_width;
  }
  if (!driver_ && purpose_) {
    return ChipWidthFor(PurposeChipLabel(*purpose_));
  }
  int reserved = chip_width_;
  for (const auto& band : outgoing_bands_) {
    reserved = std::max(reserved, band.chip_width);
  }
  return reserved;
}

bool WheelChipView::CanAnimateHalo() const {
  // Frames only for a halo someone can see: the tab is drawn and wide
  // enough; its window is on screen (IsVisibleOnScreen() covers hiding,
  // minimizing and other Spaces); and Chromium's occlusion tracking does not
  // report the window covered by other windows on the same Space.
  const views::Widget* widget = GetWidget();
  const views::View* host = parent();
  return widget && host && host->IsDrawn() &&
         host->width() >= kMinCompactHostWidth && widget->IsVisibleOnScreen() &&
         !widget->IsMinimized() && !(occlusion_ && occlusion_->IsOccluded());
}

bool WheelChipView::CanDrawDone() const {
  // IsDrawn() stays true for a tab scrolled or clipped out of the strip's
  // viewport; its visible bounds do not.
  return CanAnimateHalo() && !parent()->GetVisibleBounds().IsEmpty();
}

int WheelChipView::HandoverProgress() const {
  return handover_.is_animating()
             ? static_cast<int>(kHandoffSteps *
                                motion::EaseSettle(handover_.GetCurrentValue()))
             : kHandoffSteps;
}

void WheelChipView::FinishHandover() {
  outgoing_bands_.clear();
  if (parent()) {
    parent()->InvalidateLayout();
  }
  RepaintHost();
}

void WheelChipView::PaintDriverWipe(
    gfx::Canvas& canvas,
    const gfx::RectF& area,
    base::FunctionRef<void(WheelDriver, int)> paint) const {
  const int progress = HandoverProgress();
  if (outgoing_bands_.empty() || progress == kHandoffSteps) {
    paint(*driver_, chip_width_);
    return;
  }
  // Both clips are complementary: transparent gaps in the incoming compact
  // glyph cannot expose an outgoing ring or dot in the revealed span.
  const auto regions = WheelHandoffRegions(
      area.width(), motion::EaseSettle(handover_.GetCurrentValue()),
      base::i18n::IsRTL());
  {
    gfx::ScopedCanvas clip(&canvas);
    canvas.ClipRect(gfx::RectF(area.x() + regions.outgoing_x, area.y(),
                               regions.outgoing_width, area.height()));
    paint(outgoing_bands_.back().driver, chip_width_);
  }
  {
    gfx::ScopedCanvas clip(&canvas);
    canvas.ClipRect(gfx::RectF(area.x() + regions.incoming_x, area.y(),
                               regions.incoming_width, area.height()));
    paint(*driver_, chip_width_);
  }
}


void WheelChipView::PaintChip(gfx::Canvas& canvas,
                              std::optional<WheelDriver> driver,
                              const gfx::RectF& chip) const {
  const ui::ColorProvider* colors = GetColorProvider();
  if (!colors) {
    return;
  }
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  // Live capture paints REC in its own red hue, even over a You or Magican
  // driver; Needs you keeps its amber hue. Without a driver or REC the chip
  // is a purpose in Magican's colours.
  const bool recording =
      recording_ && (!driver || *driver != WheelDriver::kNeedsYou);
  const WheelDriver hue = driver.value_or(WheelDriver::kMagican);
  const auto background = recording ? kColorMagicanDriverRecBackground
                                    : DriverBackgroundColorId(hue);
  flags.setColor(colors->GetColor(background));
  canvas.DrawRoundRect(chip, chip.height() / 2, flags);

  const auto foreground = recording ? kColorMagicanDriverRecForeground
                                    : DriverForegroundColorId(hue);
  const SkColor label_color = colors->GetColor(foreground);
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
  std::u16string label;
  if (driver) {
    label = LabelFor(*driver);
  } else if (recording) {
    label = kRecordingLabel;
  } else {
    // OnPaint() asks for a driverless chip only with REC or a purpose.
    label = PurposeChipLabel(*purpose_);
  }
  canvas.DrawStringRectWithFlags(
      label, ChipFont(), label_color,
      gfx::ToEnclosingRect(gfx::RectF(label_left, chip.y(),
                                      label_right - label_left, chip.height())),
      gfx::Canvas::NO_SUBPIXEL_RENDERING);
}

void WheelChipView::PaintDot(gfx::Canvas& canvas,
                             WheelDriver driver,
                             const gfx::PointF& center) const {
  const ui::ColorProvider* colors = GetColorProvider();
  if (!colors) {
    return;
  }
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(colors->GetColor(DriverForegroundColorId(driver)));
  // Each driver has its own shape, so the mark is not told apart by colour
  // alone: You a ring, Magican a dot, Needs you a diamond, a peer a square.
  switch (driver) {
    case WheelDriver::kYou:
      flags.setStyle(cc::PaintFlags::kStroke_Style);
      flags.setStrokeWidth(1.0f);
      canvas.DrawCircle(center, kCompactRadius, flags);
      break;
    case WheelDriver::kMagican:
      canvas.DrawCircle(center, kCompactRadius, flags);
      break;
    case WheelDriver::kNeedsYou: {
      SkPathBuilder diamond;
      diamond.moveTo(center.x(), center.y() - kCompactDiamondHalf)
          .lineTo(center.x() + kCompactDiamondHalf, center.y())
          .lineTo(center.x(), center.y() + kCompactDiamondHalf)
          .lineTo(center.x() - kCompactDiamondHalf, center.y())
          .close();
      canvas.DrawPath(diamond.detach(), flags);
      break;
    }
    case WheelDriver::kPeer: {
      canvas.DrawRoundRect(
          gfx::RectF(center.x() - kCompactDiamondHalf,
                     center.y() - kCompactDiamondHalf, 2 * kCompactDiamondHalf,
                     2 * kCompactDiamondHalf),
          kCompactDiamondHalf / 2, flags);
      break;
    }
  }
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
  // Saved Still, or OS reduced motion without a saved level: a solid ring.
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
  if (driver_ != WheelDriver::kNeedsYou || !GetWidget()) {
    return;
  }
  // A saved Still is observable: SetMotionLevel calls UpdateHalo again when
  // the preference changes. Do not wake a timer for a static ring.
  if (motion_level_ == motion::Level::kStill) {
    halo_pause_.Stop();
    halo_.Stop();
    RepaintHost();
    return;
  }
  // The one halo path. No loop for OS reduced motion
  // when no level was pushed, or while the halo is out
  // of sight (hidden tab, occluded or minimized window): no frames, only a
  // timer that looks again a few periods later. A saved Full keeps the
  // pulse under OS reduced motion. Visibility and occlusion changes also
  // call back here, so the loop resumes as soon as it can be seen.
  if (HaloIsStill() || !CanAnimateHalo()) {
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
  halo_pause_.Stop();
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
