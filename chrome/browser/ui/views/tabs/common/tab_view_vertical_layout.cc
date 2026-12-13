// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/tabs/common/tab_view_vertical_layout.h"

#include <optional>

#include "base/feature_list.h"
#include "chrome/browser/glic/browser_ui/tab_underline_view.h"
#include "chrome/browser/magican/wheel/wheel_presentation.h"
#include "chrome/browser/ui/layout_constants.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state.h"
#include "chrome/browser/ui/views/tabs/common/tab_view.h"
#include "chrome/browser/ui/views/tabs/shared/tab_strip_types.h"
#include "chrome/browser/ui/views/tabs/tab/alert_indicator_button.h"
#include "chrome/browser/ui/views/tabs/tab/tab_close_button.h"
#include "chrome/browser/ui/views/tabs/tab/tab_icon.h"
#include "chrome/browser/ui/views/tabs/tab/tab_title.h"
#include "chrome/browser/ui/views/tabs/tab_style_views.h"
#include "chrome/common/magican_features.h"
#include "components/tabs/public/tab_interface.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/view_utils.h"

namespace {
constexpr int kIconDesignWidth = 16;
// The text follows the icon track ending 48 DIP from the rail edge.
constexpr int kIconTrackEnd = 48;
constexpr int kTitleMinWidth = 10;
constexpr int kHorizontalInset = 8;
constexpr int kDefaultPadding = 4;
constexpr int kForeignMarkerSize = 15;
constexpr int kTitleWidthWithForeignLabel = 30;
}  // namespace

TabViewVerticalLayout::TabViewVerticalLayout() = default;
TabViewVerticalLayout::~TabViewVerticalLayout() = default;

void TabViewVerticalLayout::OnInstalled(views::View* host) {
  TabView::LayoutManager::OnInstalled(host);
  tab_children_configs_ = {
      TabChildConfig(TabView().close_button_, kIconDesignWidth, kDefaultPadding,
                     /*align_leading=*/false,
                     /*expand=*/false),
      TabChildConfig(TabView().alert_indicator_, kIconDesignWidth,
                     kDefaultPadding,
                     /*align_leading=*/false,
                     /*expand=*/false,
                     /*decorate_on_collapse=*/true),
      TabChildConfig(TabView().icon_, kIconDesignWidth, kHorizontalInset,
                     /*align_leading=*/true,
                     /*expand=*/false),
      TabChildConfig(TabView().title_, kTitleMinWidth, kDefaultPadding,
                     /*align_leading=*/true,
                     /*expand=*/true)};
}

views::ProposedLayout TabViewVerticalLayout::CalculateProposedLayout(
    const views::SizeBounds& size_bounds) const {
  const int width =
      size_bounds.width().value_or(tabs::kVerticalTabStripUncollapsedMaxWidth);
  const int height = GetLayoutConstant(
      TabView().pinned_ ? LayoutConstant::kVerticalTabPinnedHeight
                        : LayoutConstant::kVerticalTabHeight);
  views::ProposedLayout layouts;
  layouts.host_size = gfx::Size(width, height);

  const auto* tab = TabView().GetTabInterface();
  const int collapsed_row_width = TabView::CollapsedWidth();
  const bool group_peek =
      TabView().collapsed_ &&
      base::FeatureList::IsEnabled(chrome::features::kMagicanLeftLoom);
  const bool compact_pair_side =
      tab && tab->IsSplit() && width <= collapsed_row_width &&
      !TabView().tab_styling()->UsesTerminalLook();
  if (compact_pair_side) {
    // Each half of a folded pair keeps its favicon, even on hover. The two
    // normal tab views retain their individual context menus and drag handles.
    gfx::Rect icon_bounds(layouts.host_size);
    icon_bounds.ClampToCenteredSize(
        gfx::Size(kIconDesignWidth, kIconDesignWidth));
    for (const auto& child : tab_children_configs_) {
      const bool favicon = child.view == TabView().icon_;
      layouts.child_layouts.emplace_back(child.view.get(), favicon,
                                         favicon ? icon_bounds : gfx::Rect());
    }
    layouts.child_layouts.emplace_back(TabView().wheel_chip_.get(), false,
                                       gfx::Rect());
    layouts.child_layouts.emplace_back(
        TabView().foreign_automation_label_.get(), false, gfx::Rect());
    return layouts;
  }

  gfx::Rect bounds_remaining = gfx::Rect(layouts.host_size);
  const gfx::Insets content_insets = TabView().tab_styling()->GetContentsInsets();
  bounds_remaining.Inset(content_insets);
  const int icon_track_reservation =
      kIconTrackEnd -
      GetLayoutConstant(LayoutConstant::kVerticalTabStripHorizontalPadding) -
      content_insets.left();

  // If the tab is collapsed but animating with a wider width then we shouldn't
  // center the contents.
  const bool is_centered = (TabView().pinned_ || TabView().collapsed_) &&
                           !TabView().IsInExpandOnHover(width);

  const bool foreign = TabView().tab_data_.has_foreign_devtools;
  gfx::Rect label_bounds;
  std::optional<gfx::Rect> wheel_chip_bounds;
  bool fixed_track = false;
  int placed_children = 0;
  for (const auto& original_child : tab_children_configs_) {
    auto child = original_child;
    if (child.view == TabView().icon_ && tab &&
        (!tab->GetGroup() || group_peek) && !TabView().pinned_ &&
        !TabView().tab_styling()->UsesTerminalLook() &&
        width >= collapsed_row_width &&
        (is_centered || bounds_remaining.width() > icon_track_reservation)) {
      // A tab keeps its folded icon axis during a peek, also inside a
      // group. Expanded groups keep their normal indent.
      child.min_width = icon_track_reservation;
      child.padding = 0;
      fixed_track = true;
    }
    if (foreign && child.view == TabView().title_ && !is_centered) {
      const gfx::Size badge_size =
          TabView().foreign_automation_label_->GetPreferredSize();
      if (bounds_remaining.width() >=
          badge_size.width() + kDefaultPadding + kTitleWidthWithForeignLabel) {
        label_bounds = gfx::Rect(
            bounds_remaining.right() - badge_size.width(),
            bounds_remaining.y() +
                (bounds_remaining.height() - badge_size.height()) / 2,
            badge_size.width(), badge_size.height());
        bounds_remaining.Inset(
            gfx::Insets().set_right(badge_size.width() + kDefaultPadding));
      }
    }
    const bool can_render_child =
        is_centered
            ? (placed_children == 0)
            : (child.min_width + child.padding < bounds_remaining.width() ||
               placed_children < 2);
    const bool is_child_visible = IsChildVisible(child.view, width);
    if (is_child_visible && can_render_child) {
      if (child.view == TabView().title_ && !is_centered) {
        // Reserve the whole chip view, including its halo, before laying out
        // the title. The foreign-automation label was reserved above and
        // keeps its own space when both indicators are present.
        constexpr int kHalo = magican::wheel::WheelChipView::kHaloMargin;
        int title_right = bounds_remaining.right() - kHalo;
        wheel_chip_bounds = TabView().wheel_chip_->PlaceAfterTitle(
            width, height, bounds_remaining.x() + kHalo, title_right);
        if (wheel_chip_bounds) {
          bounds_remaining.Inset(gfx::Insets().set_right(
              bounds_remaining.right() - title_right + kHalo));
        }
      }
      gfx::Rect child_bounds =
          GetChildBounds(bounds_remaining, child, is_centered);
      if (child.view == TabView().icon_ && fixed_track) {
        child_bounds.set_x((collapsed_row_width - child_bounds.width()) / 2);
      }
      layouts.child_layouts.emplace_back(child.view.get(), is_child_visible,
                                         child_bounds);

      if (!is_centered) {
        bounds_remaining.Inset(
            child.align_leading
                ? gfx::Insets().set_left(child.padding + child.min_width)
                : gfx::Insets().set_right(child.padding + child.min_width));
      }

      placed_children += 1;
    } else if (child.decorate_on_collapse) {
      layouts.child_layouts.emplace_back(
          child.view.get(), is_child_visible,
          gfx::Rect(width / 2, height / 2, 0, 0));
    } else {
      layouts.child_layouts.emplace_back(
          child.view.get(), is_child_visible,
          gfx::Rect(bounds_remaining.x(), bounds_remaining.y(), 0, 0));
    }
  }

  layouts.child_layouts.emplace_back(TabView().foreign_automation_label_.get(),
                                     !label_bounds.IsEmpty(), label_bounds);
  const bool show_icon = foreign && label_bounds.IsEmpty() &&
                         width >= 2 * kForeignMarkerSize &&
                         height >= kForeignMarkerSize + 2;
  // Keep the compact status on the favicon side in a narrow expanded row.
  // In a folded row the centered close control may replace the favicon, so
  // keep the status against the trailing edge, below the control's center.
  const int icon_left = is_centered ? width - kForeignMarkerSize - 2
                                    : kHorizontalInset + 5;
  layouts.child_layouts.emplace_back(
      TabView().foreign_automation_icon_.get(), show_icon,
      show_icon ? gfx::Rect(icon_left, height - kForeignMarkerSize - 2,
                            kForeignMarkerSize, kForeignMarkerSize)
                : gfx::Rect());

  // A folded or narrow row keeps the existing compact driver marker.
  layouts.child_layouts.emplace_back(TabView().wheel_chip_.get(),
                                     wheel_chip_bounds.has_value(),
                                     wheel_chip_bounds.value_or(gfx::Rect()));

  if (TabView().glic_tab_underline_view_) {
    const gfx::Rect glic_bounds =
        gfx::Rect(0, 0, 2 * glic::TabUnderlineView::kEffectThickness, height);
    layouts.child_layouts.emplace_back(
        TabView().glic_tab_underline_view_.get(),
        TabView().glic_tab_underline_view_->GetVisible(), glic_bounds);
  }

  return layouts;
}

gfx::Rect TabViewVerticalLayout::GetChildBounds(const gfx::Rect& container,
                                                const TabChildConfig& config,
                                                const bool center) const {
  int preferred_width;
  int preferred_height;
  if (config.expand) {
    preferred_width = container.width() - config.padding;
    // The only expandable view is the views::Label. Just get the line height to
    // make calculating bounds cheaper.
    views::Label* label = views::AsViewClass<views::Label>(config.view);
    CHECK(label);
    preferred_height = label->GetLineHeight();
  } else {
    const gfx::Size preferred_size = config.view->GetPreferredSize();
    preferred_width = preferred_size.width();
    preferred_height = preferred_size.height();
  }

  // Some icons have larger sizes to account for decoration. Make a distinction
  // between the design width and the actual width.
  const int design_width =
      config.expand ? container.width() - config.padding : config.min_width;

  int x = container.x();
  if (center) {
    x += 0.5 * (container.width() - preferred_width);
  } else if (config.align_leading) {
    x += 0.5 * (design_width - preferred_width);
  } else {
    x += container.width() - 0.5 * (design_width + preferred_width);
  }
  const int y = container.y() + 0.5 * (container.height() - preferred_height);

  return gfx::Rect(x, y, preferred_width, preferred_height);
}

bool TabViewVerticalLayout::IsChildVisible(const views::View* child_view,
                                           const int width) const {
  if (child_view == TabView().title_) {
    // Pinned titles should be visible in the expand on hover state when the
    // width is sufficient to show the title.
    return TabView().tab_styling()->UsesTerminalLook() || !TabView().pinned_ ||
           TabView().IsInExpandOnHover(width);
  }

  if (child_view == TabView().alert_indicator_) {
    const std::optional<tabs::TabAlert> current_alert_state =
        TabView().alert_indicator_->showing_alert_state();
    if (TabView().glic_tab_underline_view_ &&
        (current_alert_state == tabs::TabAlert::kGlicAccessing ||
         current_alert_state == tabs::TabAlert::kGlicSharing ||
         current_alert_state == tabs::TabAlert::kAiModeSharing)) {
      return false;
    }
    return current_alert_state.has_value();
  }

  if (child_view == TabView().icon_) {
    return !TabView().tab_styling()->UsesTerminalLook() &&
           (!TabView().pinned_ ||
            !IsChildVisible(TabView().alert_indicator_, width));
  }

  if (child_view == TabView().close_button_) {
    if (TabView().pinned_) {
      return false;
    }

    // When uncollapsing the tabstrip, intentionally start showing the close
    // button on active non-hovered tabs a little bit sooner than reaching the
    // uncollapsed min width, because otherwise the close buttons in a grouped
    // split tab will visibly show up at different times due to rounding.
    constexpr int kUncollapsedMinWidthThreshold = 3;

    const bool hovered_or_focused =
        TabView().hovered_ || TabView().HasFocus() ||
        (TabView().close_button_ && TabView().close_button_->HasFocus());
    if (width <
        TabView().UncollapsedMinWidth() - kUncollapsedMinWidthThreshold) {
      return TabView().active_ && hovered_or_focused;
    }

    return TabView().active_ || hovered_or_focused;
  }

  NOTREACHED() << "Unknown tab child view";
}
