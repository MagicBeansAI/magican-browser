// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_PRESENTATION_H_
#define CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_PRESENTATION_H_

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/function_ref.h"
#include "base/scoped_observation.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/magican/wheel/wheel_state.h"
#include "components/prefs/pref_change_registrar.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/color/color_id.h"
#include "ui/gfx/animation/animation_delegate.h"
#include "ui/gfx/animation/linear_animation.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"

namespace gfx {
class Animation;
class Canvas;
}  // namespace gfx

namespace tabs {
class TabInterface;
}  // namespace tabs

namespace ui {
class ColorProvider;
}

namespace magican::wheel {

class WindowOcclusionWatcher;

// Give the chip and strip animations started by the same Wheel event one tick.
void UseWheelHandoffClock(gfx::Animation& animation);

// The status sentence for tooltips, hover cards and accessible names.
int DriverLabelId(WheelDriver driver);
std::u16string DriverLabelText(WheelDriver driver, bool tutor);

// The driver chip's label: "You", "Magican" or "Needs you".
int DriverChipLabelId(WheelDriver driver);

// kColorMagicanDriver*: the hue for marks, and the chip's fill and label.
ui::ColorId DriverHueColorId(WheelDriver driver);
ui::ColorId DriverBackgroundColorId(WheelDriver driver);
ui::ColorId DriverForegroundColorId(WheelDriver driver);

void PaintTabTray(gfx::Canvas& canvas,
                  const gfx::Rect& bounds,
                  const ui::ColorProvider& colors);
void PaintTabCaptureMark(gfx::Canvas& canvas,
                         const gfx::Rect& favicon_bounds,
                         const ui::ColorProvider& colors);

enum class TabTrayMark { kWorking, kNeedsYou, kDone };

// Shared between the horizontal Quiet pill and the vertical Magican header.
class TabTrayButton : public views::LabelButton {
  METADATA_HEADER(TabTrayButton, views::LabelButton)

 public:
  explicit TabTrayButton(PressedCallback callback, const std::u16string& text);
  ~TabTrayButton() override;
  void SetMarks(std::vector<TabTrayMark> marks, bool motion);

 private:
  void UpdatePulse();
  void VisibilityChanged(views::View* starting_from, bool is_visible) override;
  void PaintButtonContents(gfx::Canvas* canvas) override;

  std::vector<TabTrayMark> marks_;
  bool motion_ = false;
  bool pulse_ = false;
  base::RepeatingTimer pulse_timer_;
};

// The tab's driver chip (design-language.html, "Driver chip"). It sits right
// of the title on a wide tab. A narrow tab hides this view and paints the
// driver as a coloured dot on its top edge with PaintCompactBadge(). The
// tab's accessible name and hover card already carry the state, so the chip
// is ignored by accessibility and does not take events.
//
// Motion (design-language.html): the current driver wipes in over
// kDurHandoff. An interruption keeps the visible bands until the new wipe
// reaches them. Needs you has a halo that pulses every
// kDurHalo and slows after kHaloSlowAfter. A saved Still snaps the hand-off
// and draws the halo as a solid ring. A saved Full or Calm keeps the
// hand-off, and a saved Full keeps the pulse, even when the OS asks for
// reduced motion. Battery saver does not change the level. With no saved level,
// OS reduced motion snaps the hand-off and stills the halo. In RTL the dot
// leads on the right. Nothing runs while the chip is settled and not Needs
// you.
//
// Run finished (motion-and-delight.html, "Run finished"; LaneRing.svelte's
// drawCompletion): when a seen owned tab turns Done, from its finish or from
// its last driver clearing, it plays inside one kDurHandoff frame on
// --ease-settle: the favicon ring closes in Done blue from the top, and the
// outline fades to Done blue with it, over the first 5/8; the badge fades in
// and its check draws from 9/16 to the end. It plays once per edge: a tab
// that arrives Done (attach, restore) or a repeat notification paints Done
// settled. Full and Calm play it; Still and OS reduced motion with no saved
// level paint Done at once. It starts only while the tab can be seen: drawn,
// with a non-empty visible rect inside the strip's viewport, its window on
// screen. If the tab is hidden, scrolled or clipped out of the strip, or its
// window leaves the screen, or Still comes on, it skips to Done settled; it
// does not resume when the tab comes back. A new driver ends it, and the
// driver's hue wins. Only stroke sweep, stroke dash and opacity change.
//
// It plays only for the run the tab shows (AU3.motion.6): the finish must
// carry that run's executionId (TabInterface::MarkMagicanRunFinished), and it
// plays once per executionId. A Done with no id paints settled, as does a
// second finish of a run it already played or settled for. A late, unrelated
// or earlier run's completion never makes the tab Done. The finish may draw
// only at its first edge into Done, from the finish itself or from the last
// driver clearing after it. That edge spends it even when it paints settled,
// so a driver attaching and clearing again later paints Done settled.
class WheelChipView : public views::View,
                      public gfx::AnimationDelegate,
                      public views::WidgetObserver {
  METADATA_HEADER(WheelChipView, views::View)

 public:
  // The chip shows only on a tab at least this wide, and only when the title
  // keeps at least kMinTitleWidth after it.
  static constexpr int kMinTabWidth = 120;
  static constexpr int kMinTitleWidth = 24;
  // Space between the title's end and the chip.
  static constexpr int kTitleGap = 4;
  // Room on each side of the chip for the halo. The view is this much wider
  // than the chip on both sides and as tall as the tab.
  static constexpr int kHaloMargin = 14;

  WheelChipView();
  WheelChipView(const WheelChipView&) = delete;
  WheelChipView& operator=(const WheelChipView&) = delete;
  ~WheelChipView() override;

  // The tab this chip belongs to, for its window's occlusion. Without one
  // (unit tests), occlusion is not known and does not stop the halo.
  void SetTab(tabs::TabInterface* tab);

  // Updates the driver. A change between two drivers starts the hand-off.
  void SetDriver(std::optional<WheelDriver> driver);
  const std::optional<WheelDriver>& driver() const { return driver_; }

  // `finished` is the tab's IsMagicanOwned() && IsMagicanTabFinished(), and
  // `execution_id` its MagicanFinishedExecutionId(). With `animate`, a
  // not-Done to Done edge draws the Run finished moment, once per non-empty
  // `execution_id`. The host passes false for the first observation, so a
  // tab that arrives Done paints it settled.
  void SetFinished(bool finished, std::string_view execution_id, bool animate);
  bool IsDrawingDoneForTesting() const { return done_draw_.is_animating(); }
  gfx::LinearAnimation* GetDoneDrawForTesting() { return &done_draw_; }

  void SetRecording(bool recording);
  bool ShowsRecordingLabel() const {
    return recording_ && driver_ != WheelDriver::kNeedsYou && GetVisible();
  }

  // A Teach or Thread tab names its purpose in place of the You or Magican
  // driver label (tabs-two-kinds.html). Needs you keeps its own label, and
  // REC names live capture in place of You, Magican, or a purpose so an
  // active recording is never hidden behind a driver. Without a driver the
  // purpose chip uses Magican's colours.
  void SetPurpose(std::optional<TabPurposeLabel> purpose);
  const std::optional<TabPurposeLabel>& purpose() const { return purpose_; }

  // The peer's name while a peer drives: it replaces the static Peer label
  // so the chip shows who drives, not an icon alone. Empty restores the
  // static label.
  void SetPeerName(const std::u16string& peer_name);
  void SetTutor(bool tutor);

  // The label the visible chip paints, or empty when it paints none.
  std::u16string GetLabelForTesting() const;

  // The saved Full, Calm, or Still from a parent that has a profile. Full
  // and Calm keep kDurHandoff. Still snaps it. The halo keep loop stays
  // kDurHalo. Without a call, the hand-off uses Dur().
  void SetMotionLevel(motion::Level level);

  // The visible chip's width for the current driver, or 0 without one.
  int GetChipWidth() const { return chip_width_; }

  // Fits the chip after a title spanning [`title_left`, `title_right`) in a
  // host `host_width` x `host_height`. On success, moves `title_right` to
  // leave room and returns this view's bounds. The REC label uses this slot
  // when no driver label is present. Narrow tabs keep their compact marks.
  std::optional<gfx::Rect> PlaceAfterTitle(int host_width,
                                           int host_height,
                                           int title_left,
                                           int& title_right) const;

  // Paints the tab outline and favicon ring using the chip's handoff phase.
  void PaintTabOwnership(gfx::Canvas& canvas,
                         const tabs::TabInterface& tab,
                         const gfx::Rect& tab_bounds,
                         const gfx::Rect& favicon_bounds,
                         const ui::ColorProvider& colors) const;

  // Paints the narrow-tab form on the host's top edge: the driver dot when
  // this view is hidden, and the external-debugger marker in `foreground`.
  // The host calls this from its OnPaint.
  void PaintCompactBadge(gfx::Canvas& canvas,
                         int host_width,
                         bool has_foreign_devtools,
                         SkColor foreground) const;

  // views::View:
  void OnPaint(gfx::Canvas* canvas) override;
  void OnThemeChanged() override;
  void AddedToWidget() override;
  void RemovedFromWidget() override;
  void VisibilityChanged(views::View* starting_from, bool is_visible) override;

  // views::WidgetObserver:
  void OnWidgetVisibilityChanged(views::Widget* widget, bool visible) override;
  void OnWidgetVisibilityOnScreenChanged(views::Widget* widget,
                                         bool visible) override;
  void OnWidgetDestroying(views::Widget* widget) override;

  // gfx::AnimationDelegate:
  void AnimationProgressed(const gfx::Animation* animation) override;
  void AnimationEnded(const gfx::Animation* animation) override;

 private:
  // A chip's rect in this view's coordinates, on the side away from the title.
  gfx::RectF ChipRect(int chip_width) const;

  // The label and width for `driver`, after the purpose. Needs you is never
  // renamed.
  std::u16string LabelFor(WheelDriver driver) const;
  int WidthFor(WheelDriver driver) const;

  // Reserve room for the current chip and the remaining outgoing bands.
  int ReservedChipWidth() const;

  // Whether a halo frame could be seen: the host is drawn, and its window is
  // on screen (not hidden, minimized or on another Space) and not covered by
  // other windows on the same Space.
  bool CanAnimateHalo() const;

  // Whether a Run finished frame could be seen: CanAnimateHalo() and some of
  // the host inside every ancestor's bounds, so not scrolled or clipped out
  // of the strip's viewport.
  bool CanDrawDone() const;

  // The eased wipe progress, in steps from 0 to kHandoffSteps.
  int HandoverProgress() const;
  void FinishHandover();
  void PaintDriverWipe(gfx::Canvas& canvas,
                       const gfx::RectF& area,
                       base::FunctionRef<void(WheelDriver, int)> paint) const;

  void PaintChip(gfx::Canvas& canvas,
                 std::optional<WheelDriver> driver,
                 const gfx::RectF& chip) const;
  void PaintDot(gfx::Canvas& canvas,
                WheelDriver driver,
                const gfx::PointF& center) const;

  // Paints the Needs-you ring `inset` outside `shape`, a pill or a circle.
  // Paints nothing between slowed pulses.
  void PaintHalo(gfx::Canvas& canvas,
                 const gfx::RectF& shape,
                 float inset) const;

  // A pushed Still is still. A pushed Full or Calm keeps the pulse. With no
  // pushed level, OS reduced motion is still.
  bool HaloIsStill() const;

  // kDurHandoff through the saved level, or Dur() when none was pushed.
  base::TimeDelta HandoffDuration() const;

  // Finished with nobody driving: the ring paints Done.
  bool IsDone() const { return finished_ && !driver_; }

  // On the first edge into Done after a live finish of a new run, spends
  // that finish and starts the Run finished draw if it can be seen. Ends the
  // draw when the tab is no longer Done.
  void UpdateDoneDraw(bool was_done);

  // The eased progress of the Run finished phase that runs from `start` to
  // `end` of the draw (fractions of it). 1 when nothing is drawing.
  float DoneDrawPhase(double start, double end) const;

  // Refreshes the saved motion level for this tab's current profile.
  void RefreshMotionPreference();

  // Starts or stops the halo for the current driver.
  void UpdateHalo();
  void StartHaloPulse();

  // Repaints the host, whose OnPaint draws the compact form.
  void RepaintHost();

  std::optional<WheelDriver> driver_;
  bool recording_ = false;
  std::optional<TabPurposeLabel> purpose_;
  std::u16string peer_name_;
  bool tutor_ = false;
  // Empty until a parent pushes the saved level. Empty keeps Dur().
  std::optional<motion::Level> motion_level_;
  PrefChangeRegistrar motion_pref_changes_;
  // Measured once per driver change; layout asks for it often.
  int chip_width_ = 0;
  struct DriverBand {
    WheelDriver driver;
    int chip_width;
    // The trailing edge of this band, in reading order.
    int end;
  };
  // Subpixel steps avoid retaining an unbounded number of bands when driver
  // changes arrive faster than the wipe can finish.
  static constexpr int kHandoffSteps = 256;
  std::vector<DriverBand> outgoing_bands_;
  // The wipe's span stays constant across retargets. The chips in those
  // bands keep their individual widths, aligned away from the title.
  int wipe_width_ = 0;
  gfx::LinearAnimation handover_{this};

  // From the host's last SetFinished(). False until the host seeds it.
  bool finished_ = false;
  // The run of a live, identified finish that has not yet reached Done (a
  // driver may still own the chip). One-shot: the first edge into Done moves
  // it to `drawn_execution_id_`, whether that edge draws or paints settled.
  std::string pending_execution_id_;
  // The run whose finish this chip last drew, settled or was seeded with. Its
  // next finish is a repeat and paints settled.
  std::string drawn_execution_id_;
  // The Run finished draw: the ring closes, then the check draws. It shares
  // the handoff clock.
  gfx::LinearAnimation done_draw_{this};

  // One pulse per run. Restarted from AnimationEnded, or after a pause once
  // the halo has slowed.
  gfx::LinearAnimation halo_{this};
  base::TimeTicks needs_you_since_;
  base::OneShotTimer halo_pause_;

  // Declared after the timers: its callback calls StartHaloPulse().
  std::unique_ptr<WindowOcclusionWatcher> occlusion_;

  base::ScopedObservation<views::Widget, views::WidgetObserver>
      widget_observation_{this};
};

}  // namespace magican::wheel

#endif  // CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_PRESENTATION_H_
