// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/tab_strip_region_view.h"

#include <algorithm>
#include <cmath>

#include "base/functional/bind.h"
#include "ui/base/metadata/metadata_impl_macros.h"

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

void TabStripRegionView::UpdateMagicanDeckClip() {
  if (layer()) {
    // Grow over the page below the region's committed height; the page only
    // moves when the final height is committed once at the end.
    layer()->SetClipRect(gfx::Rect(
        0, 0, width(),
        height() + std::max(0, magican_deck_painted_ - magican_deck_committed_)));
  }
}

int TabStripRegionView::AnimateMagicanUpperDeckHeight(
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
    magican_deck_duration_ = duration;
    magican_deck_started_ = now;
    if (duration.is_positive()) {
      if (!layer()) {
        SetPaintToLayer();
        layer()->SetFillsBoundsOpaquely(false);
      }
      magican_deck_timer_.Start(
          FROM_HERE, base::Milliseconds(16),
          base::BindRepeating(
              [](TabStripRegionView* region) {
                if (base::TimeTicks::Now() - region->magican_deck_started_ >=
                    region->magican_deck_duration_) {
                  region->magican_deck_timer_.Stop();
                  region->magican_deck_committed_ =
                      region->magican_deck_target_;
                  region->magican_deck_painted_ =
                      region->magican_deck_target_;
                  if (region->layer()) {
                    region->layer()->SetClipRect(
                        gfx::Rect(0, 0, region->width(), region->height()));
                  }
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
      magican_deck_committed_ = target;
      magican_deck_painted_ = target;
      if (layer()) {
        layer()->SetClipRect(gfx::Rect(0, 0, width(), height()));
      }
    }
  }
  magican_deck_painted_ = MagicanDeckHeightAt(now);
  return magican_deck_painted_;
}

BEGIN_METADATA(TabStripRegionView)
END_METADATA
