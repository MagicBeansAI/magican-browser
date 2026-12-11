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
  if (tabs_enabled_ != enabled) {
    tabs_enabled_ = enabled;
    tabs_open_ = enabled && !tabs_prefer_collapsed;
  }
}

void LeftLoomCoordinator::SetLoomAvailable(bool available,
                                          bool tabs_prefer_collapsed) {
  if (loom_available_ != available) {
    loom_available_ = available;
    loom_open_ = false;
    if (!available) {
      tabs_open_ = tabs_enabled_ && !tabs_prefer_collapsed;
    }
  }
}

void LeftLoomCoordinator::RequestTabsCollapse(bool collapse) {
  if (tabs_enabled_) {
    tabs_open_ = !collapse;
  }
}

void LeftLoomCoordinator::RequestLoomExpansion(bool expanded) {
  if (loom_available_) {
    loom_open_ = expanded;
  }
}

LeftLoomCoordinator::Dock LeftLoomCoordinator::dock() const {
  if (loom_open_) {
    return tabs_open_ ? Dock::kBoth : Dock::kLoom;
  }
  return tabs_open_ ? Dock::kTabs : Dock::kNone;
}

void LeftLoomCoordinator::SetPreferredWidth(int width) {
  preferred_width_ = std::clamp(width, kMinOpenWidth, kMaxOpenWidth);
}

bool LeftLoomCoordinator::RestoreDock(std::string_view choice) {
  if (!loom_available_) {
    return false;
  }
  if (choice != "loom" && choice != "tabs" && choice != "both" &&
      choice != "none") {
    return false;
  }
  loom_open_ = choice == "loom" || choice == "both";
  tabs_open_ = tabs_enabled_ && (choice == "tabs" || choice == "both");
  return true;
}

const char* LeftLoomCoordinator::DockForSession() const {
  switch (dock()) {
    case Dock::kLoom:
      return "loom";
    case Dock::kTabs:
      return "tabs";
    case Dock::kBoth:
      return "both";
    case Dock::kNone:
      return "none";
  }
  return "none";
}

int LeftLoomCoordinator::ReservedWidth(int width_after_tabs_and_side_panel,
                                       int minimum_page_width) const {
  if ((!loom_available_ && !loom_loading_) ||
      width_after_tabs_and_side_panel - minimum_page_width < kFoldedWidth) {
    return 0;
  }
  if (loom_loading_) {
    return kFoldedWidth;
  }
  if (thread_on_left_) {
    return kFoldedWidth;
  }

  const int available = width_after_tabs_and_side_panel -
                        std::max(minimum_page_width, kPreferredPageWidth);
  const int dock_width = loom_open_ && available >= kMinOpenWidth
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
