// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/left_loom_coordinator.h"

#include <algorithm>

namespace magican {

void LeftLoomCoordinator::SetTabsEnabled(bool enabled,
                                        bool tabs_prefer_collapsed) {
  if (tabs_enabled_ == enabled) {
    return;
  }
  tabs_enabled_ = enabled;
  if (dock_ != Dock::kLoom) {
    dock_ = enabled && !tabs_prefer_collapsed ? Dock::kTabs : Dock::kNone;
  }
}

void LeftLoomCoordinator::SetLoomAvailable(bool available,
                                          bool tabs_prefer_collapsed) {
  if (loom_available_ == available) {
    return;
  }
  loom_available_ = available;
  dock_ = tabs_enabled_ && !tabs_prefer_collapsed ? Dock::kTabs : Dock::kNone;
}

void LeftLoomCoordinator::RequestTabsCollapse(bool collapse) {
  if (!tabs_enabled_) {
    return;
  }
  if (!collapse) {
    dock_ = Dock::kTabs;
  } else if (dock_ == Dock::kTabs) {
    dock_ = Dock::kNone;
  }
}

void LeftLoomCoordinator::RequestLoomExpansion(bool expanded) {
  if (!loom_available_) {
    return;
  }
  if (expanded) {
    dock_ = Dock::kLoom;
  } else if (dock_ == Dock::kLoom) {
    dock_ = Dock::kNone;
  }
}

void LeftLoomCoordinator::SetPreferredWidth(int width) {
  preferred_width_ = std::clamp(width, kMinOpenWidth, kMaxOpenWidth);
}

int LeftLoomCoordinator::ReservedWidth(int width_after_tabs_and_side_panel,
                                       int minimum_page_width) const {
  if (!loom_available_ ||
      width_after_tabs_and_side_panel - minimum_page_width < kFoldedWidth) {
    return 0;
  }
  if (dock_ == Dock::kLoom) {
    const int available =
        width_after_tabs_and_side_panel -
        std::max(minimum_page_width, kPreferredPageWidth);
    if (available >= kMinOpenWidth) {
      return std::min(available, preferred_width_);
    }
  }
  return kFoldedWidth;
}

int LeftLoomCoordinator::PaintedWidth(int reserved_width,
                                      int available_width) const {
  if (loom_peeking_ && reserved_width == kFoldedWidth) {
    return std::clamp(available_width, reserved_width, preferred_width_);
  }
  return reserved_width;
}

}  // namespace magican
