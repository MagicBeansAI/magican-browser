// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_LOCATION_BAR_MAGICAN_LINK_VIEW_H_
#define CHROME_BROWSER_UI_VIEWS_LOCATION_BAR_MAGICAN_LINK_VIEW_H_

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

#include "ui/gfx/geometry/rect.h"

namespace magican {

// The Link view contract (tabs-two-kinds.html, "Where the link view goes" and
// build rule 7; composer-bar.js `mc-topcap`). While the floor Composer is in
// Do or Teach, the toolbar row shows the page as one capsule:
//
//   Back Forward Reload | site info, address | permissions, page actions, share
//
// Each control is the browser's own view, so its state comes from where
// Chromium already keeps it: Back, Forward and Reload (and Stop while loading)
// from the command updater through the toolbar buttons, site info from the
// location icon's security state, the address from LocationBarModel, and the
// page actions from the location bar's permission, content-setting and
// page-action views. This header holds the pure part the location bar lays
// out with: the address split and the capsule row's horizontal plan.

// Which group a capsule control is in. A 1px rule separates adjacent groups.
enum class LinkViewGroup {
  kNavigation,  // Back, Forward, Reload.
  kPage,        // Site info and the address.
  kActions,     // Permissions, content settings, page actions, share.
};

struct LinkViewControl {
  LinkViewGroup group = LinkViewGroup::kPage;
  // Preferred width. Ignored for the address, which takes what is left.
  int width = 0;
  bool is_address = false;
};

struct LinkViewSpan {
  int x = 0;
  int width = 0;

  int right() const { return x + width; }
  bool operator==(const LinkViewSpan&) const = default;
};

struct LinkViewAddress {
  std::u16string_view host;
  std::u16string_view path;
};

// Space between two controls, and the capsule's padding on each side.
inline constexpr int kLinkViewGap = 4;
inline constexpr int kLinkViewInset = 3;
// The least room the address keeps in the location bar's minimum width. Hosts
// up to this width never truncate; the toolbar shrinks other items first.
inline constexpr int kLinkViewHostFloor = 154;

// Splits LocationBarModel::GetURLForDisplay() into the host, which the Link
// view never truncates while there is room for it, and the rest (path, query
// and fragment), which truncates first.
inline LinkViewAddress SplitLinkViewAddress(std::u16string_view display) {
  if (display.starts_with(u"https://")) {
    display.remove_prefix(8);
  } else if (display.starts_with(u"http://")) {
    display.remove_prefix(7);
  }
  // magican://apps/<installation> names the app, not a host: the app identity
  // is what the capsule never truncates, so the route/query elide first.
  constexpr std::u16string_view kAppsPrefix = u"magican://apps/";
  if (display.starts_with(kAppsPrefix)) {
    const size_t app_end = display.find_first_of(u"/?#", kAppsPrefix.size());
    if (app_end != std::u16string_view::npos && app_end > kAppsPrefix.size()) {
      return {display.substr(0, app_end), display.substr(app_end)};
    }
    return {display, {}};
  }
  const size_t scheme = display.find(u"://");
  const size_t host_end = display.find_first_of(
      u"/?#", scheme == std::u16string_view::npos ? 0 : scheme + 3);
  if (host_end == std::u16string_view::npos || host_end == 0) {
    return {display, {}};
  }
  return {display.substr(0, host_end), display.substr(host_end)};
}

// The host's share of `address_width`: all of it while it fits, so only the
// path elides. Below that the host elides from its head, keeping the
// registrable end of the name in view.
inline int LinkViewHostWidth(int address_width, int host_width) {
  return std::clamp(host_width, 0, std::max(0, address_width));
}

// Width of every control but the address, with the gaps between all of them.
inline int LinkViewAdornmentWidth(
    const std::vector<LinkViewControl>& controls) {
  if (controls.empty()) {
    return 0;
  }
  int width = kLinkViewGap * (static_cast<int>(controls.size()) - 1);
  for (const auto& control : controls) {
    if (!control.is_address) {
      width += std::max(0, control.width);
    }
  }
  return width;
}

// The capsule's least width in the location bar: every control at its
// preferred width and `kLinkViewHostFloor` for the address. The location bar
// reports it as its minimum, so the toolbar never squeezes a control out.
inline int LinkViewMinimumWidth(const std::vector<LinkViewControl>& controls) {
  return LinkViewAdornmentWidth(controls) + kLinkViewHostFloor +
         2 * kLinkViewInset;
}

// The capsule's horizontal place in [space_x, space_x + space_width): centred
// on `axis`, the page's centre line, while that leaves room on both sides;
// shifted to stay inside the space when only `minimum_width` fits; clamped to
// the space when even that does not.
inline LinkViewSpan PlaceLinkViewCapsule(int space_x,
                                         int space_width,
                                         int axis,
                                         int preferred_width,
                                         int minimum_width) {
  space_width = std::max(0, space_width);
  const int right = space_x + space_width;
  const int centre = std::clamp(axis, space_x, right);
  const int symmetric_room = 2 * std::min(centre - space_x, right - centre);
  const int width = std::min(
      space_width,
      std::max(std::min(preferred_width, symmetric_room), minimum_width));
  return {std::clamp(centre - width / 2, space_x, right - width), width};
}

struct LinkViewRow {
  LinkViewSpan capsule;
  // One span per input control, in the same order.
  std::vector<LinkViewSpan> controls;
  int host_width = 0;
  int path_width = 0;
  // x of each 1px rule between groups, centred in the gap.
  std::vector<int> rules;
};

// Lays the Link view row out. The address gets what the other controls leave:
// the path elides first, then the host (from its head). The other controls
// keep their preferred width. The gaps shrink to preserve the full host when
// it fits between the controls. The capsule uses spare room on either side of
// the page axis when that helps keep the full host visible. Otherwise the gaps
// shrink to preserve the compact reservation before the last controls clip.
inline LinkViewRow PlanLinkViewRow(int space_x,
                                   int space_width,
                                   int axis,
                                   const std::vector<LinkViewControl>& controls,
                                   int host_width,
                                   int path_width,
                                   std::optional<int> minimum_host_width =
                                       std::nullopt) {
  host_width = std::max(0, host_width);
  path_width = std::max(0, path_width);
  const int adornments = LinkViewAdornmentWidth(controls);
  const int insets = 2 * kLinkViewInset;
  const int gap_count =
      controls.empty() ? 0 : static_cast<int>(controls.size()) - 1;
  const int control_width = adornments - gap_count * kLinkViewGap;
  const int host_floor =
      std::clamp(minimum_host_width.value_or(host_width), 0, host_width);
  const int full_host_minimum = control_width + host_width + insets;
  int minimum_width = adornments + host_floor + insets;
  if (full_host_minimum <= space_width) {
    minimum_width = std::max(minimum_width, full_host_minimum);
  }
  LinkViewRow row;
  row.capsule = PlaceLinkViewCapsule(
      space_x, space_width, axis, adornments + host_width + path_width + insets,
      minimum_width);
  const int content_x =
      row.capsule.x + std::min(kLinkViewInset, row.capsule.width / 2);
  const int content_right =
      std::max(content_x, row.capsule.right() - kLinkViewInset);
  const int content_width = content_right - content_x;
  const int address_room = std::max(0, content_width - control_width);
  const int address_reservation =
      address_room >= host_width ? host_width : host_floor;
  const int gap = gap_count == 0
                      ? 0
                      : std::clamp(
                            (address_room - address_reservation) / gap_count,
                            0, kLinkViewGap);
  const int address_width = address_room - gap_count * gap;
  row.host_width = LinkViewHostWidth(address_width, host_width);
  row.path_width = std::min(path_width, address_width - row.host_width);

  int x = content_x;
  for (size_t i = 0; i < controls.size(); ++i) {
    const int wanted =
        controls[i].is_address ? address_width : std::max(0, controls[i].width);
    const int width = std::min(wanted, std::max(0, content_right - x));
    row.controls.push_back({std::min(x, content_right), width});
    if (gap > 1 && i + 1 < controls.size() &&
        controls[i + 1].group != controls[i].group &&
        x + wanted + gap < content_right) {
      row.rules.push_back(x + wanted + gap / 2);
    }
    x += wanted + gap;
  }
  return row;
}

// The capsule's paint (tabs-two-kinds.html `.lcap`, build rule 7), always in
// the window theme's accent: a 1px edge of the accent at 32% over the line
// colour, a 4px halo at 6%, and a `0 6px 20px -10px` glow at 30%.
// Host typography shared by the Link view capsule and the flying address
// copy that travels between the top row and the Composer dock.
inline constexpr int kLinkViewHostFontSize = 13;
inline constexpr float kLinkViewEdgeAccent = 0.32f;
inline constexpr int kLinkViewHaloWidth = 4;
inline constexpr int kLinkViewHaloAlpha = 15;  // 6% of 255.
inline constexpr int kLinkViewGlowAlpha = 77;  // 30% of 255.
inline constexpr int kLinkViewGlowOffsetY = 6;
inline constexpr int kLinkViewGlowBlur = 20;
inline constexpr int kLinkViewGlowSpread = -10;

// gfx::ShadowValue has no spread. A negative CSS spread shrinks the shape
// before it is blurred, so the location bar blurs this smaller shape, and the
// capsule's own fill then covers the shape itself.
inline gfx::Rect LinkViewGlowShape(const gfx::Rect& capsule) {
  gfx::Rect shape = capsule;
  shape.Inset(-kLinkViewGlowSpread);
  return shape;
}

inline int LinkViewGlowRadius(int capsule_radius) {
  return std::max(0, capsule_radius + kLinkViewGlowSpread);
}

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_LOCATION_BAR_MAGICAN_LINK_VIEW_H_
