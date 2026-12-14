// Copyright 2025 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_FRAME_TAB_STRIP_REGION_VIEW_H_
#define CHROME_BROWSER_UI_VIEWS_FRAME_TAB_STRIP_REGION_VIEW_H_

#include <algorithm>
#include <memory>
#include <optional>

#include "base/functional/callback_helpers.h"
#include "base/timer/timer.h"
#include "chrome/browser/ui/tabs/tab_data.h"
#include "chrome/browser/ui/views/frame/browser_root_view.h"
#include "components/tab_groups/tab_group_id.h"
#include "components/tabs/public/tab_interface.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/accessible_pane_view.h"

namespace tabs {
struct TabData;
}

class BrowserWindowInterface;
class TabDragContext;
class TabDragTarget;
class TabHoverCardController;
class TabStripObserver;

class ExpandOnHoverLock {
 public:
  virtual ~ExpandOnHoverLock() = default;
};

enum class ExpandOnHoverLockType {
  // This forces the tab strip to collapse and prevents expansion. This should
  // be used when there is some other high priority UI element (e.g. omnibox)
  // that will overlay over the tab strip.
  kForceCollapse,
  // This forces the current state to persist. It should be used when the user
  // is interacting with a bubble or context menu so that their interaction with
  // the tab strip is not interrupted.
  kKeepCurrentState,
  // This forces the tab strip to be expanded and prevents collapse. This is
  // used during tab dragging so it is clear to the user which tab is being
  // dragged.
  kKeepExpanded
};

// This class serves as the single point of interaction for all consumers of
// tabstrip-related functionality. This should only be owned by BrowserView and
// backed by the View container responsible for managing the tabstrip.
class TabStripRegionView : public views::AccessiblePaneView,
                           public BrowserRootView::DropTarget {
  METADATA_HEADER(TabStripRegionView, views::AccessiblePaneView)

 public:
  ~TabStripRegionView() override = default;

  // -- Life Time Management --
  virtual void InitializeTabStrip() = 0;
  virtual void ResetTabStrip() = 0;
  virtual int MagicanUpperDeckHeight(int available_width);
  // The deck height the current transition settles at; 0 without a deck.
  int magican_deck_target() const { return magican_deck_target_; }
  // BrowserView layout reserves this height: unchanged during a transition so
  // the page never resizes per frame, and committed once when it finishes.
  int MagicanCommittedDeckHeight() const { return magican_deck_committed_; }
  // Extra painted deck height that draws over the page below the region.
  int MagicanOverflowDeckHeight() const {
    return std::max(0, magican_deck_painted_ - magican_deck_committed_);
  }

  // -- View State Queries --
  virtual bool IsTabStripEditable() const = 0;
  virtual void DisableTabStripEditingForTesting() = 0;
  virtual bool IsTabStripCloseable() const = 0;
  virtual void UpdateLoadingAnimations(const base::TimeDelta& elapsed_time) = 0;
  virtual std::optional<int> GetFocusedTabIndex() const = 0;
  virtual const tabs::TabData& GetTabData(const tabs::TabHandle& tab) = 0;
  virtual views::View* GetTabStripView() = 0;
  virtual bool IsPositionInWindowCaption(const gfx::Point& point) = 0;
  virtual TabHoverCardController* GetHoverCardController() = 0;

  // -- UI anchoring --
  virtual views::View* GetTabAnchorView(const tabs::TabHandle& tab) = 0;
  virtual views::View* GetTabGroupAnchorView(
      const tab_groups::TabGroupId& group) = 0;

  // -- Tab Group UI State --
  virtual void OnTabGroupFocusChanged(
      std::optional<tab_groups::TabGroupId> new_focused_group_id,
      std::optional<tab_groups::TabGroupId> old_focused_group_id) = 0;

  // --- Glass Frame --
  virtual void OnGlassFrameEligibilityChanged(bool is_eligible) = 0;

  // -- Drag and drop --
  virtual TabDragContext* GetDragContext() = 0;
  virtual TabDragTarget* GetTabDragTarget(
      const gfx::Point& point_in_screen) = 0;
  std::optional<BrowserRootView::DropIndex> GetDropIndex(
      const ui::DropTargetEvent& event) override = 0;
  BrowserRootView::DropTarget* GetDropTarget(
      gfx::Point loc_in_local_coords) override = 0;
  views::View* GetViewForDrop() override = 0;
  // These system drag & drop methods should forward the events to
  // TabDragController to support its fallback tab dragging mode in the case
  // where the platform can't support the usual run loop based mode.
  bool CanDrop(const OSExchangeData& data) override = 0;
  bool GetDropFormats(
      int* formats,
      std::set<ui::ClipboardFormatType>* format_types) override = 0;
  void OnDragEntered(const ui::DropTargetEvent& event) override = 0;
  int OnDragUpdated(const ui::DropTargetEvent& event) override = 0;
  void OnDragExited() override = 0;

  // -- Observers --
  virtual void SetTabStripObserver(TabStripObserver* observer) = 0;

  // -- Locks --
  virtual std::unique_ptr<ExpandOnHoverLock> GetExpandOnHoverLock(
      ExpandOnHoverLockType lock_type) = 0;

 protected:
  void OnBoundsChanged(const gfx::Rect& previous_bounds) override;
  int AnimateMagicanUpperDeckHeight(BrowserWindowInterface& window,
                                   int target,
                                   base::TimeDelta duration);
  // Called inside layout when the deck's target turns on or off.
  virtual void OnMagicanDeckToggled() {}

 private:
  int MagicanDeckHeightAt(base::TimeTicks now) const;
  void UpdateMagicanDeckClip();
  void RestoreMagicanDeckClip();
  std::optional<gfx::Rect> magican_deck_original_clip_;
  int magican_deck_from_ = 0;
  int magican_deck_target_ = 0;
  int magican_deck_committed_ = 0;
  int magican_deck_painted_ = 0;
  base::TimeTicks magican_deck_started_;
  base::TimeDelta magican_deck_duration_;
  base::ScopedClosureRunner magican_deck_motion_;
  base::RepeatingTimer magican_deck_timer_;
};

#endif  // CHROME_BROWSER_UI_VIEWS_FRAME_TAB_STRIP_REGION_VIEW_H_
