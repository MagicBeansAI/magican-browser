// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_FRAME_LEFT_LOOM_COORDINATOR_H_
#define CHROME_BROWSER_UI_VIEWS_FRAME_LEFT_LOOM_COORDINATOR_H_

namespace magican {

// Owns the dock choice for one browser window. The tab strip controller owns
// native tab preferences and both hosts own their contents and focus.
class LeftLoomCoordinator {
 public:
  enum class Dock { kNone, kLoom, kTabs };

  static constexpr int kFoldedWidth = 58;
  static constexpr int kDefaultWidth = 262;
  static constexpr int kMinOpenWidth = 220;
  static constexpr int kMaxOpenWidth = 360;
  static constexpr int kPreferredPageWidth = 640;

  void SetTabsEnabled(bool enabled, bool tabs_prefer_collapsed);
  void SetLoomAvailable(bool available, bool tabs_prefer_collapsed);
  void RequestTabsCollapse(bool collapse);
  void RequestLoomExpansion(bool expanded);
  void SetPreferredWidth(int width);
  void SetLoomPeeking(bool peeking) { loom_peeking_ = peeking; }
  bool IsLoomPeeking() const { return loom_peeking_; }

  bool loom_available() const { return loom_available_; }
  Dock dock() const { return dock_; }
  int preferred_width() const { return preferred_width_; }
  bool ShouldFoldTabs() const {
    return loom_available_ && tabs_enabled_ && dock_ != Dock::kTabs;
  }

  // The hard page minimum controls whether even the folded rail fits. The
  // preferred page budget controls whether the selected open rail fits.
  int ReservedWidth(int width_after_tabs_and_side_panel,
                    int minimum_page_width) const;
  int PaintedWidth(int reserved_width, int available_width) const;

 private:
  Dock dock_ = Dock::kNone;
  bool loom_available_ = false;
  bool tabs_enabled_ = false;
  bool loom_peeking_ = false;
  int preferred_width_ = kDefaultWidth;
};

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_FRAME_LEFT_LOOM_COORDINATOR_H_
