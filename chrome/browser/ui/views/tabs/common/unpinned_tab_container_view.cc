// Copyright 2025 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/tabs/common/unpinned_tab_container_view.h"

#include <algorithm>

#include "base/strings/string_number_conversions.h"
#include "chrome/browser/magican/wheel/wheel_presentation.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/layout_constants.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_style.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state_controller.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/tabs/common/dragged_tabs_container.h"
#include "chrome/browser/ui/views/tabs/common/split_tab_view.h"
#include "chrome/browser/ui/views/tabs/common/tab_collection_animating_layout_manager.h"
#include "chrome/browser/ui/views/tabs/common/tab_collection_node.h"
#include "chrome/browser/ui/views/tabs/common/tab_drag_handler.h"
#include "chrome/browser/ui/views/tabs/common/tab_group_view.h"
#include "chrome/browser/ui/views/tabs/common/tab_strip_collection_controller.h"
#include "chrome/browser/ui/views/tabs/common/tab_view.h"
#include "chrome/browser/ui/views/tabs/common/unpinned_tab_container_view_horizontal_layout.h"
#include "chrome/browser/ui/views/tabs/common/unpinned_tab_container_view_vertical_layout.h"
#include "components/tabs/public/tab_collection.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/layout/layout_types.h"
#include "ui/views/layout/proposed_layout.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_targeter.h"
#include "ui/views/view_targeter_delegate.h"
#include "ui/views/view_utils.h"

namespace {

// The following are percentages used to determine the amount that dragged
// tabs must be peeking into/out of a tab group view in order for the handling
// drag container to change.
//
// If the group is handling the drag, then the dragged tabs should
// exit the group if 10% of the header's size (height or width) is peeking out
// of the group.
//
// If this (the unpinned tabs container) is handling the drag, then
// the dragged tabs should enter the group if 40% of the header's size
// (height or width) is peeking into the group.
//
// The latter percentage should be greater than the former
// to make it easy to place dragged tabs between two groups.
constexpr float kMinHeaderHeightPctForGroupExit = 0.1;
constexpr float kMinHeaderHeightPctForGroupEntry = 0.4;
static_assert(kMinHeaderHeightPctForGroupExit <
              kMinHeaderHeightPctForGroupEntry);

class UnpinnedTabContainerViewTargeter : public views::ViewTargeterDelegate {
 public:
  explicit UnpinnedTabContainerViewTargeter(views::View* view) : view_(view) {}
  ~UnpinnedTabContainerViewTargeter() override = default;

  bool DoesIntersectRect(const views::View* target,
                         const gfx::Rect& rect) const override {
    gfx::Rect content_bounds;
    for (const views::View* child : view_->children()) {
      if (child->GetVisible()) {
        content_bounds.Union(child->GetMirroredBounds());
      }
    }
    return content_bounds.Intersects(rect);
  }

 private:
  raw_ptr<views::View> view_;
};

std::unique_ptr<UnpinnedTabContainerView::LayoutManager>
CreateUnpinnedTabContainerViewLayout(TabStripOrientation orientation) {
  if (orientation == TabStripOrientation::kVertical) {
    return std::make_unique<UnpinnedTabContainerViewVerticalLayout>();
  }
  return std::make_unique<UnpinnedTabContainerViewHorizontalLayout>();
}

}  // namespace

UnpinnedTabContainerView::UnpinnedTabContainerView(
    TabCollectionNode* collection_node)
    : DraggedTabsContainer(
          static_cast<views::View&>(*this),
          collection_node,
          collection_node && collection_node->orientation() ==
                                 TabStripOrientation::kHorizontal
              ? DragAxes::kHorizontalOnly
              : DragAxes::kVerticalOnly,
          collection_node && collection_node->orientation() ==
                                 TabStripOrientation::kHorizontal
              ? DragLayout::kHorizontal
              : DragLayout::kVertical),
      orientation_(collection_node->orientation()),
      collection_node_(collection_node),
      layout_manager_(*SetLayoutManager(std::make_unique<
                                        TabCollectionAnimatingLayoutManager>(
          CreateUnpinnedTabContainerViewLayout(orientation_),
          /*delegate=*/*this,
          collection_node->GetController()->animation_coordinator(),
          /*animation_axis=*/
          orientation_ == TabStripOrientation::kHorizontal
              ? TabCollectionAnimatingLayoutManager::AnimationAxis::kHorizontal
              : TabCollectionAnimatingLayoutManager::AnimationAxis::kVertical,
          /*animate_host_size=*/true))) {
  SetEventTargeter(std::make_unique<views::ViewTargeter>(
      std::make_unique<UnpinnedTabContainerViewTargeter>(this)));

  collection_node->set_remove_child_from_node(base::BindRepeating(
      &TabCollectionAnimatingLayoutManager::AnimateAndDestroyChildView,
      base::Unretained(&layout_manager_.get())));
  collection_node->set_attach_child_to_node(base::BindRepeating(
      &TabCollectionAnimatingLayoutManager::AnimateAndReparentView,
      base::Unretained(&layout_manager_.get())));

  node_destroyed_subscription_ = collection_node_->RegisterWillDestroyCallback(
      base::BindOnce(&UnpinnedTabContainerView::ResetCollectionNode,
                     base::Unretained(this)));

  if (orientation_ == TabStripOrientation::kVertical) {
    auto* state_controller =
        collection_node_->GetController()->GetStateController();
    CHECK(state_controller);
    magican_header_ =
        AddChildView(std::make_unique<magican::wheel::TabTrayButton>(
            base::BindRepeating(&UnpinnedTabContainerView::ToggleMagicanSection,
                                base::Unretained(this)),
            u"✦ Magican"));
    user_header_ = AddChildView(std::make_unique<magican::wheel::TabTrayButton>(
        base::BindRepeating(&UnpinnedTabContainerView::ToggleUserSection,
                            base::Unretained(this)),
        u"Your tabs"));
    magican_header_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    user_header_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    collapsed_state_changed_subscription_ =
        state_controller->RegisterOnCollapseChanged(base::BindRepeating(
            &UnpinnedTabContainerView::OnCollapseStateChanged,
            base::Unretained(this)));
  } else {
    magican_header_ =
        AddChildView(std::make_unique<magican::wheel::TabTrayButton>(
            base::BindRepeating(&UnpinnedTabContainerView::ToggleMagicanSection,
                                base::Unretained(this)),
            u"✦"));
  }
}

UnpinnedTabContainerView::~UnpinnedTabContainerView() = default;

bool UnpinnedTabContainerView::IsMagicanOwnedChild(
    const views::View& child) const {
  const auto* node = GetCollectionNodeFromView(child);
  if (!node) {
    return false;
  }
  auto data = node->GetNodeData();
  if (const auto* tab =
          std::get_if<tabs::ConstDanglingUntriagedTabInterface>(&data)) {
    return (*tab)->IsMagicanOwned();
  }
  const auto collection_tabs =
      std::get<tabs::ConstDanglingUntriagedTabCollection>(data)
          ->GetTabsRecursive();
  return !collection_tabs.empty() && collection_tabs.front()->IsMagicanOwned();
}

void UnpinnedTabContainerView::SetMagicanUpperDeckHeight(int height) {
  if (magican_upper_deck_height_ != height) {
    magican_upper_deck_height_ = height;
    InvalidateLayout();
  }
}

bool UnpinnedTabContainerView::IsHorizontallyQuiet() const {
  if (orientation_ != TabStripOrientation::kHorizontal || !collection_node_) {
    return false;
  }
  auto* browser =
      collection_node_->GetController()->GetBrowserView()->browser();
  return browser->GetTabStripModel()->magican_tabs_quiet();
}

void UnpinnedTabContainerView::ToggleMagicanSection() {
  if (orientation_ == TabStripOrientation::kHorizontal && collection_node_) {
    auto* view = collection_node_->GetController()->GetBrowserView();
    view->SetMagicanTabsQuiet(!IsHorizontallyQuiet());
    InvalidateLayout();
    return;
  }
  magican_section_folded_ = !magican_section_folded_;
  InvalidateLayout();
}

void UnpinnedTabContainerView::ToggleUserSection() {
  user_section_folded_ = !user_section_folded_;
  InvalidateLayout();
}

void UnpinnedTabContainerView::UpdateSectionHeaders() {
  if (!collection_node_ || !magican_header_) {
    return;
  }
  int owned = 0;
  int user = 0;
  std::vector<magican::wheel::TabTrayMark> marks;
  const auto visit = [&](const auto& self,
                         const TabCollectionNode& node) -> void {
    if (const auto* view = views::AsViewClass<TabView>(node.view())) {
      if (const auto* tab = view->GetTabInterface()) {
        if (tab->IsMagicanOwned()) {
          ++owned;
          if (view->data().wheel_driver ==
              magican::wheel::WheelDriver::kNeedsYou) {
            marks.push_back(magican::wheel::TabTrayMark::kNeedsYou);
          } else if (tab->IsMagicanTabFinished()) {
            marks.push_back(magican::wheel::TabTrayMark::kDone);
          } else {
            marks.push_back(magican::wheel::TabTrayMark::kWorking);
          }
        } else {
          ++user;
        }
      }
      return;
    }
    for (const auto& child : node.children()) {
      visit(self, *child);
    }
  };
  visit(visit, *collection_node_);
  const auto* controller = collection_node_->GetController();
  const auto* browser_view =
      controller ? controller->GetBrowserView() : nullptr;
  const bool animate =
      browser_view &&
      browser_view
              ->LeftRailAnimationDuration(
                  /*peek=*/false)
              .value_or(base::Milliseconds(350)) >= base::Milliseconds(350);
  const bool has_alert =
      std::ranges::find(marks, magican::wheel::TabTrayMark::kNeedsYou) !=
      marks.end();
  const bool quiet = IsHorizontallyQuiet();
  if (orientation_ == TabStripOrientation::kVertical || quiet) {
    magican_header_->SetMarks(std::move(marks), animate);
  } else {
    magican_header_->SetMarks({}, false);
  }
  if (orientation_ == TabStripOrientation::kHorizontal) {
    magican_header_->SetText(IsHorizontallyQuiet()
                                 ? u"✦ " + base::NumberToString16(owned)
                             : magican_upper_deck_height_ ? u"Quiet"
                                                          : u"✦");
    magican_header_->SetAccessibleName(
        IsHorizontallyQuiet() ? u"Show Magican tabs" : u"Fold Magican tabs");
    return;
  }
  const bool showing_labels = GetTabStripCollapseState() ==
                              tabs::VerticalTabStripCollapseState::kExpanded;
  magican_header_->SetText(
      showing_labels ? u"✦  Magican  " + base::NumberToString16(owned) +
                           (magican_section_folded_ ? u"  ›" : u"  ⌄")
                     : u"✦");
  user_header_->SetText(showing_labels
                            ? u"Your tabs  " + base::NumberToString16(user) +
                                  (user_section_folded_ ? u"  ›" : u"  ⌄")
                            : u"━");
  magican_header_->SetAccessibleName(
      magican_section_folded_ ? (has_alert ? u"Expand Magican tabs, needs you"
                                           : u"Expand Magican tabs")
                              : u"Fold Magican tabs");
  user_header_->SetAccessibleName(user_section_folded_ ? u"Expand your tabs"
                                                       : u"Fold your tabs");
}

void UnpinnedTabContainerView::OnPaintBackground(gfx::Canvas* canvas) {
  TabCollectionZOrderManager::OnPaintBackground(canvas);
  if (!collection_node_ || !GetColorProvider()) {
    return;
  }
  gfx::Rect tray;
  for (auto* child : collection_node_->GetDirectChildren()) {
    if (child->GetVisible() && IsMagicanOwnedChild(*child)) {
      tray.Union(child->GetMirroredBounds());
    }
  }
  if (orientation_ == TabStripOrientation::kVertical &&
      magican_header_->GetVisible()) {
    tray.Union(magican_header_->GetMirroredBounds());
  }
  if (!tray.IsEmpty()) {
    magican::wheel::PaintTabTray(*canvas, tray, *GetColorProvider());
  }
}

void UnpinnedTabContainerView::Layout(PassKey) {
  UpdateSectionHeaders();
  LayoutSuperclass<TabCollectionZOrderManager>(this);
}

int UnpinnedTabContainerView::LayoutManager::GetUnconstrainedPreferredWidth()
    const {
  return 0;
}

void UnpinnedTabContainerView::LayoutManager::OnInstalled(views::View* host) {
  CHECK(IsViewClass<class UnpinnedTabContainerView>(host));
}

const UnpinnedTabContainerView&
UnpinnedTabContainerView::LayoutManager::UnpinnedTabContainerView() const {
  return static_cast<const class UnpinnedTabContainerView&>(*host_view());
}

bool UnpinnedTabContainerView::LayoutManager::IsChildVisibleInContainer(
    std::optional<tab_groups::TabGroupId> focused_group_id,
    const views::View* child) const {
  if (!CanBeVisible(child)) {
    return false;
  }
  auto drag_data =
      UnpinnedTabContainerView().GetVisualDataForDraggedView(*child);
  if (drag_data && drag_data->should_hide) {
    return false;
  }
  if (focused_group_id.has_value() &&
      GetGroupIdForChild(child) != focused_group_id.value()) {
    return false;
  }
  return true;
}

std::optional<tab_groups::TabGroupId>
UnpinnedTabContainerView::LayoutManager::GetFocusedGroupId() const {
  if (!UnpinnedTabContainerView().collection_node_ ||
      !UnpinnedTabContainerView().collection_node_->GetController()) {
    return std::nullopt;
  }
  return UnpinnedTabContainerView()
      .collection_node_->GetController()
      ->GetFocusedGroup();
}

std::optional<tab_groups::TabGroupId>
UnpinnedTabContainerView::LayoutManager::GetGroupIdForChild(
    const views::View* child) const {
  if (auto* group_view = views::AsViewClass<TabGroupView>(child)) {
    return group_view->GetTabGroup().id();
  }
  return std::nullopt;
}

std::optional<BrowserRootView::DropIndex>
UnpinnedTabContainerView::GetLinkDropIndex(const gfx::Point& loc_in_container) {
  if (!collection_node_) {
    return std::nullopt;
  }
  const bool is_horizontal = orientation_ == TabStripOrientation::kHorizontal;

  for (auto& child_node : collection_node_->children()) {
    auto* view = child_node->view();
    CHECK(view);
    if (is_horizontal) {
      if (loc_in_container.x() >= view->bounds().right()) {
        continue;
      }
    } else {
      if (loc_in_container.y() >= view->bounds().bottom()) {
        continue;
      }
    }

    if (child_node->type() == TabCollectionNode::Type::GROUP) {
      auto* group_view = views::AsViewClass<TabGroupView>(view);
      if (group_view->IsCollapsed()) {
        gfx::Point loc_in_group = views::View::ConvertPointToTarget(
            this, group_view, loc_in_container);
        const bool is_leading =
            is_horizontal
                ? loc_in_group.x() <
                      group_view->group_header()->bounds().CenterPoint().x()
                : loc_in_group.y() <
                      group_view->group_header()->bounds().CenterPoint().y();
        return GetDragHandler().GetLinkDropIndexForNode(
            *group_view->collection_node(),
            is_leading ? DragPositionHint::kBefore : DragPositionHint::kAfter);
      }
      // Recursive call into the group view.
      gfx::Point loc_in_group =
          views::View::ConvertPointToTarget(this, group_view, loc_in_container);
      return group_view->GetLinkDropIndex(loc_in_group);
    }

    gfx::Point loc_in_child =
        views::View::ConvertPointToTarget(this, view, loc_in_container);

    // If the drag is over the margins from the edges of the tab, then
    // consider this drag as a before/after rather than over.
    constexpr double kDragOverMargins = 0.2;
    std::optional<DragPositionHint> hint;
    const int child_coord = is_horizontal ? loc_in_child.x() : loc_in_child.y();
    const int child_size = is_horizontal ? view->width() : view->height();
    if (child_coord < child_size * kDragOverMargins) {
      hint = DragPositionHint::kBefore;
    } else if (child_coord > child_size * (1 - kDragOverMargins)) {
      hint = DragPositionHint::kAfter;
    } else if (child_node->type() == TabCollectionNode::Type::SPLIT) {
      // If landing in the middle of the split, let the split view decide which
      // tab to replace.
      auto* split_view = views::AsViewClass<SplitTabView>(view);
      gfx::Point loc_in_split =
          views::View::ConvertPointToTarget(this, split_view, loc_in_container);
      return split_view->GetLinkDropIndex(loc_in_split);
    } else {
      hint = std::nullopt;
    }
    return GetDragHandler().GetLinkDropIndexForNode(*child_node, hint);
  }

  // Fallback to the end of the container.
  return GetDragHandler().GetLinkDropIndexForNode(*collection_node_,
                                                  std::nullopt);
}

bool UnpinnedTabContainerView::IsDragging() const {
  if (!collection_node_ || !collection_node_->GetController()) {
    return false;
  }
  return GetDragHandler().IsDragging();
}

bool UnpinnedTabContainerView::IsViewDragging(
    const views::View& child_view) const {
  if (!collection_node_ || !collection_node_->GetController()) {
    return false;
  }
  return GetDragHandler().IsViewDragging(child_view);
}

bool UnpinnedTabContainerView::ShouldAnimateOpacityForAddAndRemove(
    const views::View& child_view) const {
  if (orientation_ == TabStripOrientation::kHorizontal) {
    return false;
  }
  // Only animate opacity for tab views.
  return views::IsViewClass<TabView>(&child_view);
}

bool UnpinnedTabContainerView::ShouldSnapToTarget(
    const views::View& child_view) const {
  return views::IsViewClass<SplitTabView>(&child_view);
}

bool UnpinnedTabContainerView::ShouldAnimateLayout() {
  if (!collection_node_) {
    return false;
  }
  return collection_node_->GetController()->ShouldAnimateLayout();
}

gfx::Size UnpinnedTabContainerView::GetTargetPreferredSize() const {
  return layout_manager_->GetTargetPreferredSize();
}

int UnpinnedTabContainerView::GetUnconstrainedPreferredWidth() const {
  return static_cast<const UnpinnedTabContainerView::LayoutManager*>(
             layout_manager_->target_layout_manager())
      ->GetUnconstrainedPreferredWidth();
}

void UnpinnedTabContainerView::ResetCollectionNode() {
  collapsed_state_changed_subscription_ = {};
  collection_node_ = nullptr;
}

void UnpinnedTabContainerView::OnCollapseStateChanged(
    tabs::VerticalTabStripCollapseState state) {
  InvalidateLayout();
}

views::ScrollView* UnpinnedTabContainerView::GetScrollViewForContainer() const {
  if (!collection_node_) {
    return nullptr;
  }
  return views::ScrollView::GetScrollViewForContents(
      const_cast<UnpinnedTabContainerView*>(this));
}

void UnpinnedTabContainerView::UpdateTargetLayoutForDrag(
    const std::vector<const views::View*>& views_to_snap) {
  layout_manager_->ResetViewsToTargetLayout(views_to_snap);
}
const views::ProposedLayout& UnpinnedTabContainerView::GetLayoutForDrag()
    const {
  return layout_manager_->target_layout();
}

DraggedTabsContainer& UnpinnedTabContainerView::GetTabDragTarget(
    const gfx::Point& point_in_screen) {
  if (GetDragHandler().IsDraggingGroups()) {
    // Don't consider other tab group views as a drag target if we're dragging
    // a group header already.
    return *this;
  }

  gfx::Point point_in_container =
      views::View::ConvertPointFromScreen(this, point_in_screen);
  std::optional<gfx::Rect> dragging_view_bounds =
      IsHandlingDrag() ? std::make_optional(
                             GetDraggingViewsBoundsAtPoint(point_in_container))
                       : std::nullopt;
  const views::ProposedLayout& target_layout = layout_manager_->target_layout();
  const bool is_horizontal = orientation_ == TabStripOrientation::kHorizontal;
  for (const views::ChildLayout& layout : target_layout.child_layouts) {
    if (!layout.visible || IsViewDragging(*layout.child_view)) {
      continue;
    }
    auto* group_view = views::AsViewClass<TabGroupView>(layout.child_view);
    if (!group_view || group_view->IsCollapsed()) {
      continue;
    }

    if (group_view->IsGroupFocused()) {
      return *group_view;
    }

    if (group_view->IsHandlingDrag()) {
      if (ShouldDragRemainInGroup(*group_view, layout.bounds,
                                  point_in_screen)) {
        return *group_view;
      } else {
        return *this;
      }
    }

    const gfx::Rect group_bounds = GetMirroredRect(layout.bounds);
    if (dragging_view_bounds) {
      const auto header_size = is_horizontal
                                   ? group_view->group_header()->width()
                                   : group_view->group_header()->height();
      const auto required_overlap_amount =
          header_size * kMinHeaderHeightPctForGroupEntry;
      if (HasMinimumOverlap(
              *dragging_view_bounds, group_bounds,
              is_horizontal ? std::make_optional(required_overlap_amount)
                            : std::nullopt,
              is_horizontal ? std::nullopt
                            : std::make_optional(required_overlap_amount))) {
        return *group_view;
      }
    } else if (is_horizontal
                   ? (group_bounds.x() <= point_in_container.x() &&
                      group_bounds.right() >= point_in_container.x())
                   : (group_bounds.y() <= point_in_container.y() &&
                      group_bounds.bottom() >= point_in_container.y())) {
      // If neither the group or this container are handling a drag and the drag
      // point falls in the group (e.g. when starting the drag), then use the
      // group.
      return *group_view;
    }
  }
  return *this;
}

bool UnpinnedTabContainerView::ShouldDragRemainInGroup(
    const TabGroupView& group_view,
    const gfx::Rect& proposed_group_bounds,
    const gfx::Point& point_in_screen) const {
  // If in focused mode, then the group should always handle the drag.
  if (group_view.IsGroupFocused()) {
    return true;
  }

  gfx::Point point_in_group =
      views::View::ConvertPointFromScreen(&group_view, point_in_screen);
  auto dragging_view_bounds_in_group =
      group_view.GetDraggingViewsBoundsAtPoint(point_in_group);
  auto dragging_view_bounds_from_group = views::View::ConvertRectToTarget(
      &group_view, this, dragging_view_bounds_in_group);

  const bool is_horizontal = orientation_ == TabStripOrientation::kHorizontal;
  const auto header_size = is_horizontal ? group_view.group_header()->width()
                                         : group_view.group_header()->height();
  const auto dragging_size = is_horizontal
                                 ? dragging_view_bounds_from_group.width()
                                 : dragging_view_bounds_from_group.height();

  // Note, it's possible the size of the group has not been updated to reflect
  // that a set of dragged tabs were added, meaning it's possible the size of
  // the dragged tabs is greater than the size of the group.
  // For this case, the tabs should remain in the group, even if the required
  // amount is peeking out, until the group has a chance to update its sizing.
  const auto required_overlap_amount =
      dragging_size - (header_size * kMinHeaderHeightPctForGroupExit);

  return HasMinimumOverlap(
      dragging_view_bounds_from_group, GetMirroredRect(proposed_group_bounds),
      is_horizontal ? std::make_optional(required_overlap_amount)
                    : std::nullopt,
      is_horizontal ? std::nullopt
                    : std::make_optional(required_overlap_amount));
}

const TabCollectionNode* UnpinnedTabContainerView::GetCollectionNodeFromView(
    const views::View& view) const {
  if (auto* tab_view = views::AsViewClass<TabView>(&view)) {
    return tab_view->collection_node();
  } else if (auto* group_view = views::AsViewClass<TabGroupView>(&view)) {
    return group_view->collection_node();
  } else if (auto* split_tab_view = views::AsViewClass<SplitTabView>(&view)) {
    return split_tab_view->collection_node();
  }
  return nullptr;
}

BEGIN_METADATA(UnpinnedTabContainerView)
END_METADATA
