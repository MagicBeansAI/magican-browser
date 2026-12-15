// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_FRAME_LEFT_LOOM_COORDINATOR_H_
#define CHROME_BROWSER_UI_VIEWS_FRAME_LEFT_LOOM_COORDINATOR_H_

#include <optional>
#include <string_view>

namespace magican {

// Owns the dock choice for one browser window. The tab strip controller owns
// native tab preferences and both hosts own their contents and focus.
class LeftLoomCoordinator {
 public:
  enum class Dock { kNone, kLoom, kTabs, kBoth };
  enum class Motion { kFull, kCalm, kStill };

  static constexpr int kFoldedWidth = 58;
  static constexpr int kDefaultWidth = 262;
  static constexpr int kMinOpenWidth = 220;
  static constexpr int kMaxOpenWidth = 360;
  static constexpr int kPreferredPageWidth = 800;
  static constexpr int kPageBudgetReturnMargin = 24;
  static constexpr int kCompanionRailGap = 8;

  LeftLoomCoordinator();
  ~LeftLoomCoordinator();

  void SetTabsEnabled(bool enabled, bool tabs_prefer_collapsed);
  void SetLoomAvailable(bool available, bool tabs_prefer_collapsed);
  void SetLoomLoading(bool loading) { loom_loading_ = loading; }
  void RequestTabsCollapse(bool collapse);
  void RequestLoomExpansion(bool expanded);
  void SetPreferredWidth(int width);
  bool RestoreDock(std::string_view choice);
  const char* DockForSession() const;
  void SetLoomPeeking(bool peeking) { loom_peeking_ = peeking; }
  void SetPeekProgress(double progress) { peek_progress_ = progress; }
  // Returns true when a deferred fold reaches rest and the page may widen
  // once. Ticks in between never change ReservedWidth.
  bool SetDockProgress(int start_width, double progress) {
    dock_start_width_ = start_width;
    dock_progress_ = progress;
    if (progress < 1.0 && !IsLoomDocked() && start_width > kFoldedWidth) {
      fold_commit_pending_ = true;
    }
    if (progress >= 1.0 && fold_commit_pending_) {
      fold_commit_pending_ = false;
      return true;
    }
    return false;
  }
  void SetMotion(Motion motion) { motion_ = motion; }
  Motion motion() const { return motion_; }
  bool IsLoomPeeking() const { return loom_peeking_; }
  void SetReservedWidthForLayout(int width) { has_reserved_width_ = width > 0; }
  bool has_reserved_width() const { return has_reserved_width_; }
  double peek_progress() const { return peek_progress_; }
  bool IsWidthTransitionIdle() const {
    return dock_progress_ == 1.0 &&
           (peek_progress_ == 0.0 || peek_progress_ == 1.0);
  }
  void SetThreadOnLeft(bool on_left) { thread_on_left_ = on_left; }
  bool IsThreadOnLeft() const { return thread_on_left_; }

  bool loom_available() const { return loom_available_; }
  bool HasFoldedRail() const { return loom_available_ || loom_loading_; }
  // The shortcut can open a single rail with its companion folded.
  bool CanFitLoomBesideFoldedTabs(int available_width,
                                  int folded_tabs_width) const;
  Dock dock() const;
  bool loom_open() const { return loom_open_; }
  bool tabs_open() const { return tabs_open_; }
  int preferred_width() const { return preferred_width_; }
  bool ShouldFoldTabs() const;
  bool IsLoomDocked() const;
  // The explicit pin budget reserves each available left rail at its maximum.
  // Returns nullopt if Loom pinning is unavailable independently of width.
  std::optional<int> LoomPinWidthShortfall(int available_width,
                                           int maximum_tabs_width) const;
  bool CanOpenLoom(int available_width, int maximum_tabs_width) const;
  // The narrowest width (after the side panel) at which anything may dock: the
  // page keeps kPreferredPageWidth beside the folded rails. Below it the rails
  // stay folded with hover peeks and the panel floats (panels.html, "Very
  // narrow windows").
  int MinDockableWidth(int folded_tabs_width) const;
  bool CanDockAnything(int available_width, int folded_tabs_width) const;
  // The most the expanded vertical tab strip may take so that the page, the
  // folded Loom rail and both companion gaps still fit. The layout uses this
  // instead of its own copy of the arithmetic, so the pin buttons, the dock
  // decision and the layout read one budget.
  int MaxTabsWidthForPage(int width_after_side_panel) const;
  // The symmetric cap for the Loom resize handle: the page keeps
  // kPreferredPageWidth beside the folded vertical tab strip and both gaps.
  int MaxLoomWidthForPage(int width_after_side_panel,
                          int folded_tabs_width) const;
  int TabsPinWidthShortfall(int available_width, int maximum_tabs_width) const;
  void RecordRailFocus(bool loom) { prefer_loom_for_space_ = loom; }
  void UpdatePageBudget(int available_width,
                        int folded_tabs_width,
                        int maximum_tabs_width);

  // The hard page minimum controls whether even the folded rail fits. The
  // preferred page budget controls whether the selected open rail fits.
  int ReservedWidth(int width_after_tabs_and_side_panel,
                    int minimum_page_width) const;
  int PaintedWidth(int reserved_width, int available_width) const;
  // The rail's interpolated width during a dock/fold handoff, independent of
  // the width reserved for the page.
  int PaintedDockWidth(int width_after_tabs_and_side_panel,
                       int minimum_page_width) const;
  int PaintedDockWidth() const;

 private:
  int PageBudgetForFoldedRails(int folded_tabs_width) const;
  int PinWidthShortfall(int available_width, int maximum_tabs_width) const;
  int TargetDockWidth(int width_after_tabs_and_side_panel,
                      int minimum_page_width) const;

  bool loom_open_ = false;
  bool tabs_open_ = false;
  bool loom_available_ = false;
  bool loom_loading_ = false;
  bool tabs_enabled_ = false;
  bool loom_peeking_ = false;
  bool has_reserved_width_ = false;
  bool thread_on_left_ = false;
  bool prefer_loom_for_space_ = false;
  std::optional<Dock> budget_dock_;
  int preferred_width_ = kDefaultWidth;
  int dock_start_width_ = kFoldedWidth;
  double dock_progress_ = 1.0;
  bool fold_commit_pending_ = false;
  mutable int last_available_width_ = 0;
  mutable int last_minimum_page_width_ = 0;
  double peek_progress_ = 0.0;
  Motion motion_ = Motion::kFull;
};

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_FRAME_LEFT_LOOM_COORDINATOR_H_
