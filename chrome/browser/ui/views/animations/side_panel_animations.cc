// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/animations/side_panel_animations.h"

#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/ui/views/animations/common_animation_values.h"
#include "ui/base/interaction/safe_castable.h"
#include "ui/gfx/animation/tween.h"

DEFINE_SAFE_CAST_TARGET(SidePanelAnimations)

DEFINE_CLASS_BROWSER_ANIMATION_GROUP(SidePanelAnimations, kSidePanel);

// Any new motion that is added should also be set to record performance
// histograms below.
// LINT.IfChange(SidePanelMotions)
DEFINE_CLASS_BROWSER_ANIMATION_MOTION(SidePanelAnimations, kOpen);
DEFINE_CLASS_BROWSER_ANIMATION_MOTION(SidePanelAnimations,
                                      kOpenWithContentTransition);
DEFINE_CLASS_BROWSER_ANIMATION_MOTION(SidePanelAnimations, kClose);
// LINT.ThenChange(:SidePanelAnimationType)

DEFINE_CLASS_BROWSER_ANIMATION_SEQUENCE(SidePanelAnimations, kPanelWidth);
DEFINE_CLASS_BROWSER_ANIMATION_SEQUENCE(SidePanelAnimations, kMainAreaShadow);
DEFINE_CLASS_BROWSER_ANIMATION_SEQUENCE(SidePanelAnimations,
                                        kContentScrimOpacity);
DEFINE_CLASS_BROWSER_ANIMATION_SEQUENCE(SidePanelAnimations,
                                        kContentTransitionOffset);

SidePanelAnimations::SidePanelAnimations(const PrefService* prefs)
    : prefs_(prefs) {
  SetSequenceParams(kSidePanel, Persist(kPanelWidth), Persist(kMainAreaShadow));

  // Because we want to keep separate prefixes for content- vs. toolbar-height
  // panels (despite them using the same motions), instead of saving a single
  // histogram name here for `kSidePanel`, a histogram prefix will be specified
  // when starting the animation based on whether it's a true toolbar-height
  // side panel or not.

  // LINT.IfChange(SidePanelAnimationType)
  SetHistogramName(kClose, "Close");
  SetHistogramName(kOpen, "Open");
  SetHistogramName(kOpenWithContentTransition, "OpenWithContentTransition");
  // LINT.ThenChange(//tools/metrics/histograms/metadata/browser/histograms.xml:SidePanelAnimationType)
}

SidePanelAnimations::~SidePanelAnimations() = default;

std::optional<SidePanelAnimations::MotionSpecification>
SidePanelAnimations::GetMotionSpecificationImpl(
    BrowserAnimationGroup group,
    BrowserAnimationMotion motion) const {
  // MotionLevelFor includes the system reduced-motion state when the saved
  // preference is default, so resolve it afresh for every transition.
  ClearAnimationCache();
  return CachingBrowserAnimationProvider::GetMotionSpecificationImpl(group,
                                                                     motion);
}

SidePanelAnimations::GroupInfos SidePanelAnimations::GenerateAnimations()
    const {
  namespace motion = magican::motion;
  const motion::Level level = motion::MotionLevelFor(prefs_);
  const base::TimeDelta base_duration =
      level == motion::Level::kCalm ? motion::kDurQuick : motion::kDurBase;
  const int panel_animation_ms = static_cast<int>(
      motion::DurationFor(level, base_duration).InMilliseconds());
  const auto scale_ms = [panel_animation_ms](int full_motion_ms) {
    return panel_animation_ms * full_motion_ms /
           static_cast<int>(motion::kDurBase.InMilliseconds());
  };
  const bool use_flyover =
      browser_animations::GetPanelAnimationType() ==
      browser_animations::PanelAnimationType::kClipAndSingleReflow;
  const gfx::Tween::Type tween = use_flyover
                                     ? gfx::Tween::Type::ACCEL_80_DECEL_20
                                     : gfx::Tween::Type::ACCEL_45_DECEL_88;
  const auto show_shadow_sequence = Sequence(
      kMainAreaShadow, StartingValue(0.0),
      Segment(StartMs(scale_ms(150)), LengthMs(scale_ms(100)), ToValue(1.0)));
  const auto hide_shadow_sequence =
      Sequence(kMainAreaShadow, StartingValue(1.0),
               Segment(StartMs(0), LengthMs(scale_ms(100)), ToValue(0.0)));

  return Groups(Group(
      kSidePanel,
      Motion(kOpen, TotalDurationMs(panel_animation_ms), tween,
             Animate(kPanelWidth, FromValue(0.0), ToValue(1.0)),
             show_shadow_sequence),
      Motion(
          kOpenWithContentTransition, TotalDurationMs(panel_animation_ms),
          gfx::Tween::Type::LINEAR,
          Snap(kPanelWidth, FromValue(0.0), ToValue(1.0), AtMs(scale_ms(80))),
          Sequence(
              kContentScrimOpacity, StartingValue(0.0),
              Segment(StartMs(0), LengthMs(scale_ms(80)), ToValue(1.0),
                      gfx::Tween::Type::ACCEL_30_DECEL_20_85),
              Segment(StartMs(scale_ms(120)), LengthMs(scale_ms(80)),
                      ToValue(0.0), gfx::Tween::Type::ACCEL_5_70_DECEL_90)),
          Sequence(
              kContentTransitionOffset, StartingValue(0.0),
              Segment(StartMs(0), LengthMs(scale_ms(80)), ToValue(-100.0),
                      gfx::Tween::Type::ACCEL_30_DECEL_20_85),
              Segment(StartMs(scale_ms(80)), LengthMs(0), ToValue(125.0)),
              Segment(StartMs(scale_ms(80)), LengthMs(scale_ms(240)),
                      ToValue(0.0), gfx::Tween::Type::ACCEL_5_70_DECEL_90)),
          show_shadow_sequence),
      Motion(kClose, TotalDurationMs(panel_animation_ms), tween,
             Animate(kPanelWidth, FromValue(1.0), ToValue(0.0)),
             hide_shadow_sequence)));
}
