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
    budget_dock_.reset();
    tabs_enabled_ = enabled;
    tabs_open_ = enabled && !tabs_prefer_collapsed;
  }
}

void LeftLoomCoordinator::SetLoomAvailable(bool available,
                                          bool tabs_prefer_collapsed) {
  if (loom_available_ != available) {
    budget_dock_.reset();
    loom_available_ = available;
    loom_open_ = false;
    if (!available) {
      tabs_open_ = tabs_enabled_ && !tabs_prefer_collapsed;
    }
  }
}

void LeftLoomCoordinator::RequestTabsCollapse(bool collapse) {
  if (tabs_enabled_ &&
      (tabs_open_ == collapse || (!collapse && ShouldFoldTabs()))) {
    tabs_open_ = !collapse;
    budget_dock_.reset();
    if (tabs_open_) {
      prefer_loom_for_space_ = false;
    }
  }
}

void LeftLoomCoordinator::RequestLoomExpansion(bool expanded) {
  if (loom_available_ &&
      (loom_open_ != expanded || (expanded && !IsLoomDocked()))) {
    loom_open_ = expanded;
    budget_dock_.reset();
    if (loom_open_) {
      prefer_loom_for_space_ = true;
    }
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
  const bool restore_loom = choice == "loom" || choice == "both";
  const bool restore_tabs =
      tabs_enabled_ && (choice == "tabs" || choice == "both");
  if (restore_loom != loom_open_ || restore_tabs != tabs_open_) {
    budget_dock_.reset();
  }
  loom_open_ = restore_loom;
  tabs_open_ = restore_tabs;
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

bool LeftLoomCoordinator::ShouldFoldTabs() const {
  const Dock effective = budget_dock_.value_or(dock());
  return loom_available_ && tabs_enabled_ && effective != Dock::kTabs &&
         effective != Dock::kBoth;
}

bool LeftLoomCoordinator::IsLoomDocked() const {
  const Dock effective = budget_dock_.value_or(dock());
  return !thread_on_left_ &&
         (effective == Dock::kLoom || effective == Dock::kBoth);
}

int LeftLoomCoordinator::PageBudgetForFoldedRails(int folded_tabs_width) const {
  return kPreferredPageWidth + kFoldedWidth + kCompanionRailGap +
         (tabs_enabled_ ? folded_tabs_width + kCompanionRailGap : 0);
}

std::optional<int> LeftLoomCoordinator::LoomPinWidthShortfall(
    int available_width,
    int maximum_tabs_width) const {
  if (!loom_available_ || thread_on_left_) {
    return std::nullopt;
  }
  return PinWidthShortfall(available_width, maximum_tabs_width);
}

bool LeftLoomCoordinator::CanFitLoomBesideFoldedTabs(
    int available_width,
    int folded_tabs_width) const {
  return available_width >= PageBudgetForFoldedRails(folded_tabs_width) +
                                kMaxOpenWidth - kFoldedWidth;
}

int LeftLoomCoordinator::MinDockableWidth(int folded_tabs_width) const {
  return PageBudgetForFoldedRails(folded_tabs_width);
}

bool LeftLoomCoordinator::CanDockAnything(int available_width,
                                          int folded_tabs_width) const {
  return available_width >= MinDockableWidth(folded_tabs_width);
}

int LeftLoomCoordinator::MaxTabsWidthForPage(
    int width_after_side_panel) const {
  return width_after_side_panel - kPreferredPageWidth - kFoldedWidth -
         2 * kCompanionRailGap;
}

int LeftLoomCoordinator::MaxLoomWidthForPage(
    int width_after_side_panel,
    int folded_tabs_width) const {
  return width_after_side_panel - kPreferredPageWidth -
         (tabs_enabled_ ? folded_tabs_width + 2 * kCompanionRailGap : 0);
}

bool LeftLoomCoordinator::CanOpenLoom(int available_width,
                                      int maximum_tabs_width) const {
  return LoomPinWidthShortfall(available_width, maximum_tabs_width) == 0;
}

int LeftLoomCoordinator::TabsPinWidthShortfall(int available_width,
                                               int maximum_tabs_width) const {
  if (!loom_available_ || !tabs_enabled_ || available_width <= 0) {
    return 0;
  }
  return PinWidthShortfall(available_width, maximum_tabs_width);
}

int LeftLoomCoordinator::PinWidthShortfall(int available_width,
                                           int maximum_tabs_width) const {
  // With Thread on the left, the Loom is only an icon strip.
  const int loom_width = thread_on_left_ ? kFoldedWidth : kMaxOpenWidth;
  const int tabs_width =
      tabs_enabled_ ? maximum_tabs_width + kCompanionRailGap : 0;
  const int required_width =
      kPreferredPageWidth + loom_width + kCompanionRailGap + tabs_width;
  return std::max(0, required_width - available_width);
}

void LeftLoomCoordinator::UpdatePageBudget(int available_width,
                                           int folded_tabs_width,
                                           int maximum_tabs_width) {
  if (!loom_available_ || available_width <= 0) {
    return;
  }
  const bool wants_loom = loom_open_ && !thread_on_left_;
  const bool wants_tabs = tabs_open_ && tabs_enabled_;
  const int base_width = PageBudgetForFoldedRails(folded_tabs_width);
  const int loom_delta = kMaxOpenWidth - kFoldedWidth;
  const int tabs_delta = maximum_tabs_width - folded_tabs_width;
  const Dock previous = budget_dock_.value_or(dock());
  const auto fits = [&](int threshold, bool already_docked) {
    return available_width >=
           threshold +
               (budget_dock_ && !already_docked ? kPageBudgetReturnMargin : 0);
  };
  if (wants_loom && wants_tabs &&
      fits(base_width + loom_delta + tabs_delta, previous == Dock::kBoth)) {
    budget_dock_ = Dock::kBoth;
    return;
  }
  const bool loom_fits =
      wants_loom && fits(base_width + loom_delta,
                         previous == Dock::kLoom || previous == Dock::kBoth);
  const bool tabs_fit =
      wants_tabs && fits(base_width + tabs_delta,
                         previous == Dock::kTabs || previous == Dock::kBoth);
  // Keep the surviving rail while expanding. At the first fold, prefer the
  // most recently used rail, if it still fits.
  if (loom_fits && (!tabs_fit || previous == Dock::kLoom ||
                    (previous != Dock::kTabs && prefer_loom_for_space_))) {
    budget_dock_ = Dock::kLoom;
  } else {
    budget_dock_ = tabs_fit ? Dock::kTabs : Dock::kNone;
  }
}

int LeftLoomCoordinator::ReservedWidth(int width_after_tabs_and_side_panel,
                                       int minimum_page_width) const {
  last_available_width_ = width_after_tabs_and_side_panel;
  last_minimum_page_width_ = minimum_page_width;
  const int target = TargetDockWidth(width_after_tabs_and_side_panel,
                                     minimum_page_width);
  if (target == 0) {
    return 0;
  }
  // While a fold plays, the rail paints narrower over the rail's old slot;
  // the page widens once when the handoff commits.
  if (fold_commit_pending_ && target <= kFoldedWidth) {
    const int admissible = width_after_tabs_and_side_panel -
                           std::max(minimum_page_width, kPreferredPageWidth);
    return std::clamp(dock_start_width_, kFoldedWidth,
                      std::max(kFoldedWidth, admissible));
  }
  return target;
}

int LeftLoomCoordinator::TargetDockWidth(
    int width_after_tabs_and_side_panel,
    int minimum_page_width) const {
  if (!HasFoldedRail() ||
      width_after_tabs_and_side_panel - minimum_page_width < kFoldedWidth) {
    return 0;
  }
  if (loom_loading_ || thread_on_left_) {
    return kFoldedWidth;
  }
  const int available = width_after_tabs_and_side_panel -
                        std::max(minimum_page_width, kPreferredPageWidth);
  return IsLoomDocked() && available >= kMaxOpenWidth ? preferred_width_
                                                      : kFoldedWidth;
}

int LeftLoomCoordinator::PaintedDockWidth(
    int width_after_tabs_and_side_panel,
    int minimum_page_width) const {
  const int target = TargetDockWidth(width_after_tabs_and_side_panel,
                                     minimum_page_width);
  if (target == 0) {
    return 0;
  }
  const int available = width_after_tabs_and_side_panel -
                        std::max(minimum_page_width, kPreferredPageWidth);
  const int animated = static_cast<int>(
      std::lround(std::lerp(static_cast<double>(dock_start_width_),
                            static_cast<double>(target), dock_progress_)));
  return std::clamp(animated, kFoldedWidth, std::max(kFoldedWidth, available));
}

int LeftLoomCoordinator::PaintedDockWidth() const {
  if (last_available_width_ == 0) {
    return ReservedWidth(0, 0);
  }
  return PaintedDockWidth(last_available_width_, last_minimum_page_width_);
}

int LeftLoomCoordinator::PaintedWidth(int reserved_width,
                                      int available_width) const {
  if (loom_available_ && !thread_on_left_ && reserved_width == 0 &&
      available_width > 0 && (loom_peeking_ || peek_progress_ > 0.0)) {
    const int maximum = std::min(available_width, preferred_width_);
    return std::max(1, static_cast<int>(std::lround(maximum * peek_progress_)));
  }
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
