// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/tab_strip_region_view.h"

#include <algorithm>
#include <cmath>

#include "base/functional/bind.h"
#include "chrome/browser/magican/theme/window_motion_lease.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/compositor/layer.h"

int TabStripRegionView::MagicanDeckHeightAt(base::TimeTicks now) const {
  if (magican_deck_duration_.is_zero()) {
    return magican_deck_target_;
  }
  const double fraction = std::clamp(
      (now - magican_deck_started_) / magican_deck_duration_, 0.0, 1.0);
  return std::lround(std::lerp(magican_deck_from_, magican_deck_target_,
                               fraction * (2.0 - fraction)));
}

int TabStripRegionView::MagicanUpperDeckHeight(int available_width) {
  return 0;
}

void TabStripRegionView::OnBoundsChanged(const gfx::Rect& previous_bounds) {
  views::AccessiblePaneView::OnBoundsChanged(previous_bounds);
  UpdateMagicanDeckClip();
}

void TabStripRegionView::UpdateMagicanDeckClip() {
  if (magican_deck_original_clip_ && layer()) {
    // Grow over the page below the region's committed height; the page only
    // moves when the final height is committed once at the end.
    layer()->SetClipRect(gfx::Rect(
        0, 0, width(),
        height() + std::max(0, magican_deck_painted_ - magican_deck_committed_)));
  }
}

void TabStripRegionView::RestoreMagicanDeckClip() {
  if (magican_deck_original_clip_ && layer()) {
    layer()->SetClipRect(*magican_deck_original_clip_);
  }
  magican_deck_original_clip_.reset();
}

int TabStripRegionView::AnimateMagicanUpperDeckHeight(
    BrowserWindowInterface& window,
    int target,
    base::TimeDelta duration) {
  const auto now = base::TimeTicks::Now();
  // Rebase a running transition when the motion policy changes as well as
  // when the target changes. In particular, Still must settle immediately
  // even if the requested deck height has not changed.
  if (magican_deck_target_ != target ||
      (magican_deck_timer_.IsRunning() &&
       magican_deck_duration_ != duration)) {
    magican_deck_from_ = MagicanDeckHeightAt(now);
    const bool toggled = (magican_deck_target_ != 0) != (target != 0);
    magican_deck_target_ = target;
    if (toggled) {
      OnMagicanDeckToggled();
    }
    if (duration.is_positive() && !magican_deck_motion_) {
      magican_deck_motion_ = magican::motion::AcquireWindowMoment(window);
      if (!magican_deck_motion_) {
        duration = base::TimeDelta();
      }
    }
    magican_deck_duration_ = duration;
    magican_deck_started_ = now;
    if (duration.is_positive()) {
      if (!layer()) {
        SetPaintToLayer();
        layer()->SetFillsBoundsOpaquely(false);
      }
      if (!magican_deck_original_clip_) {
        magican_deck_original_clip_ = layer()->GetTargetClipRect();
      }
      magican_deck_timer_.Start(
          FROM_HERE, base::Milliseconds(16),
          base::BindRepeating(
              [](TabStripRegionView* region) {
                if (base::TimeTicks::Now() - region->magican_deck_started_ >=
                    region->magican_deck_duration_) {
                  region->magican_deck_timer_.Stop();
                  region->magican_deck_motion_.RunAndReset();
                  region->magican_deck_committed_ =
                      region->magican_deck_target_;
                  region->magican_deck_painted_ =
                      region->magican_deck_target_;
                  region->RestoreMagicanDeckClip();
                  // One layout commit at the end of the handoff.
                  region->InvalidateLayout();
                  return;
                }
                region->magican_deck_painted_ = region->MagicanDeckHeightAt(
                    base::TimeTicks::Now());
                region->UpdateMagicanDeckClip();
                // Re-layout only this region's tab strip over the page.
                region->DeprecatedLayoutImmediately();
              },
              base::Unretained(this)));
    } else {
      magican_deck_timer_.Stop();
      magican_deck_motion_.RunAndReset();
      magican_deck_committed_ = target;
      magican_deck_painted_ = target;
      RestoreMagicanDeckClip();
    }
  }
  magican_deck_painted_ = MagicanDeckHeightAt(now);
  UpdateMagicanDeckClip();
  return magican_deck_painted_;
}

BEGIN_METADATA(TabStripRegionView)
END_METADATA
