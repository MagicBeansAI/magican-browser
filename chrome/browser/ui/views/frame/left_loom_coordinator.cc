// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/left_loom_coordinator.h"

#include <algorithm>
#include <cmath>

namespace magican {

LeftLoomCoordinator::LeftLoomCoordinator() = default;
LeftLoomCoordinator::~LeftLoomCoordinator() = default;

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

bool LeftLoomCoordinator::RestoreDock(std::string_view choice) {
  if (!loom_available_) {
    return false;
  }
  if (choice == "loom") {
    dock_ = Dock::kLoom;
  } else if (choice == "tabs") {
    dock_ = tabs_enabled_ ? Dock::kTabs : Dock::kNone;
  } else if (choice == "none") {
    dock_ = Dock::kNone;
  } else {
    return false;
  }
  return true;
}

const char* LeftLoomCoordinator::DockForSession() const {
  switch (dock_) {
    case Dock::kLoom:
      return "loom";
    case Dock::kTabs:
      return "tabs";
    case Dock::kNone:
      return "none";
  }
  return "none";
}

int LeftLoomCoordinator::ReservedWidth(int width_after_tabs_and_side_panel,
                                       int minimum_page_width,
                                       bool tabs_reserve_open_width) const {
  if ((!loom_available_ && !loom_loading_) ||
      width_after_tabs_and_side_panel - minimum_page_width < kFoldedWidth) {
    return 0;
  }
  if (loom_loading_) {
    return kFoldedWidth;
  }
  // Tab and Loom animations are independent. Keep Loom folded until Tabs
  // releases its open reservation, including when the dock was just restored.
  if (thread_on_left_ || tabs_reserve_open_width) {
    return kFoldedWidth;
  }

  const int available = width_after_tabs_and_side_panel -
                        std::max(minimum_page_width, kPreferredPageWidth);
  const int dock_width = dock_ == Dock::kLoom && available >= kMinOpenWidth
                             ? std::min(available, preferred_width_)
                             : kFoldedWidth;
  const int animated = static_cast<int>(
      std::lround(std::lerp(static_cast<double>(dock_start_width_),
                            static_cast<double>(dock_width), dock_progress_)));
  return std::clamp(animated, kFoldedWidth, std::max(kFoldedWidth, available));
}

int LeftLoomCoordinator::PaintedWidth(int reserved_width,
                                      int available_width) const {
  if (peek_progress_ > 0.0 && !thread_on_left_ &&
      reserved_width >= kFoldedWidth && reserved_width < preferred_width_) {
    const int end =
        std::clamp(available_width, reserved_width, preferred_width_);
    return static_cast<int>(
        std::lround(std::lerp(static_cast<double>(reserved_width),
                              static_cast<double>(end), peek_progress_)));
  }
  return reserved_width;
}

}  // namespace magican
