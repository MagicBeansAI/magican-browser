// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STRIP_VIEW_H_
#define CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STRIP_VIEW_H_

#include <optional>
#include <string>

#include "base/functional/callback.h"
#include "base/time/time.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/magican/wheel/wheel_strip_model.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/gfx/animation/animation_delegate.h"
#include "ui/gfx/animation/linear_animation.h"
#include "ui/views/view.h"

namespace views {
class Label;
class LabelButton;
}  // namespace views

namespace magican::wheel {

inline constexpr int kWheelStripViewId = 90413015;
inline constexpr int kWheelStripRowHeight = kStatusStripRowDip;

// The one status.wheel strip. The chip stays the chip. This view paints the
// decision from DecideWheelStrip and invokes the enabled action only.
class WheelStripView : public views::View, public gfx::AnimationDelegate {
  METADATA_HEADER(WheelStripView, views::View)

 public:
  using ActionCallback = base::RepeatingCallback<void(WheelStripCall)>;

  explicit WheelStripView(ActionCallback action);
  WheelStripView(const WheelStripView&) = delete;
  WheelStripView& operator=(const WheelStripView&) = delete;
  ~WheelStripView() override;

  void SetBands(const WheelStripDecision& decision,
                const std::u16string& capture_status,
                const std::u16string& capture_scope,
                bool live_capture);
  void SetCaptureControls(bool paused,
                          base::RepeatingClosure toggle,
                          base::RepeatingClosure stop);
  // The disclosure overrides both labels (for example "Start listening" and
  // "Cancel"); an empty one keeps Pause/Resume or Stop.
  void SetCaptureControlsWithLabel(bool paused,
                                   base::RepeatingClosure toggle,
                                   base::RepeatingClosure stop,
                                   std::u16string_view toggle_label,
                                   std::u16string_view stop_label,
                                   base::RepeatingClosure open_notes = {},
                                   bool retry_notes = false);
  void AnnounceCaptureNotesUnavailable();
  // The region-picker control. The capture row shows the button while the
  // closure is set; the click runs it. The caller owns the picker call and
  // its guards (the view stays free of helper dependencies).
  void SetCapturePick(base::RepeatingClosure pick_region);
  const WheelStripDecision& decision() const { return decision_; }

  // The saved Full, Calm, or Still. Full and Calm keep kDurHandoff. Still
  // snaps the hue wipe. Without a call, the wipe uses Dur().
  void SetMotionLevel(motion::Level level);

  // gfx::AnimationDelegate:
  void AnimationProgressed(const gfx::Animation* animation) override;
  void AnimationEnded(const gfx::Animation* animation) override;

  // views::View:
  void OnThemeChanged() override;
  void VisibilityChanged(views::View* starting_from, bool is_visible) override;

 private:
  class PositionView;
  class WheelRow;
  class RecDot;
  class CaptureStrip;

  void SetDecision(const WheelStripDecision& decision);
  void OnAction();
  void OnCaptureToggle();
  void OnCaptureStop();
  void OnCapturePickRegion();
  void OnCaptureOpenNotes();
  void ApplyColors();
  bool CanAnimate() const;
  void StopMotion();
  void FinishHandoff();
  void SetSettleOffset(float y);
  std::u16string ActionLabel() const;
  base::TimeDelta HandoffDuration() const;

  WheelStripDecision decision_;
  // Empty until the presenter pushes the saved level. Empty keeps Dur().
  std::optional<motion::Level> motion_level_;
  ActionCallback action_;
  raw_ptr<views::View> bands_ = nullptr;
  raw_ptr<CaptureStrip> capture_row_ = nullptr;
  raw_ptr<RecDot> rec_dot_ = nullptr;
  raw_ptr<views::Label> capture_ = nullptr;
  raw_ptr<views::Label> capture_scope_ = nullptr;
  raw_ptr<views::LabelButton> capture_toggle_ = nullptr;
  raw_ptr<views::LabelButton> capture_stop_ = nullptr;
  raw_ptr<views::LabelButton> capture_pick_ = nullptr;
  raw_ptr<views::LabelButton> capture_open_notes_ = nullptr;
  base::RepeatingClosure toggle_capture_;
  base::RepeatingClosure stop_capture_;
  base::RepeatingClosure pick_region_;
  base::RepeatingClosure open_capture_notes_;
  bool live_capture_ = false;
  int row_count_ = 0;
  raw_ptr<views::Label> foreign_notice_ = nullptr;
  raw_ptr<WheelRow> wheel_row_ = nullptr;
  raw_ptr<PositionView> position_ = nullptr;
  std::optional<WheelDriver> outgoing_driver_;
  raw_ptr<views::Label> message_ = nullptr;
  raw_ptr<views::Label> detail_ = nullptr;
  raw_ptr<views::LabelButton> button_ = nullptr;
  gfx::LinearAnimation handover_;
  gfx::LinearAnimation settle_;
};

}  // namespace magican::wheel

#endif  // CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STRIP_VIEW_H_
