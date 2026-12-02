// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_THEME_MAGICAN_MOTION_H_
#define CHROME_BROWSER_MAGICAN_THEME_MAGICAN_MOTION_H_

#include "base/time/time.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/geometry/cubic_bezier.h"

// Native motion tokens (plans/designs/motion-and-delight.html, "Tokens").
// Each constant is the CSS token of the same name. Only the tokens native
// code uses are here; add others when a caller needs them.
namespace magican::motion {

// --dur-handoff: the wheel changing hands.
inline constexpr base::TimeDelta kDurHandoff = base::Milliseconds(350);

// --dur-halo: one Needs-you halo pulse. A loop, so reduced motion swaps it
// for a static ring rather than zeroing it.
inline constexpr base::TimeDelta kDurHalo = base::Milliseconds(1600);

// After this long unattended, the halo pulses once every
// kHaloSlowPeriods periods instead of every period.
inline constexpr base::TimeDelta kHaloSlowAfter = base::Seconds(20);
inline constexpr int kHaloSlowPeriods = 4;

// A one-shot duration under the system's reduced-motion setting: zero.
inline base::TimeDelta Dur(base::TimeDelta duration) {
  return gfx::Animation::PrefersReducedMotion() ? base::TimeDelta()
                                                : duration;
}

// --ease-settle, cubic-bezier(0.22, 1, 0.36, 1): things that land.
inline double EaseSettle(double t) {
  return gfx::CubicBezier(0.22, 1, 0.36, 1).Solve(t);
}

}  // namespace magican::motion

#endif  // CHROME_BROWSER_MAGICAN_THEME_MAGICAN_MOTION_H_
