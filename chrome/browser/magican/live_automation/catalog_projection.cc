// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/catalog_projection.h"

#include <cstddef>
#include <string_view>

#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/accessibility/ax_node.h"
#include "ui/accessibility/ax_tree.h"

namespace magican::live_automation {
namespace {

using ax::mojom::Role;
using ax::mojom::State;
using ax::mojom::StringAttribute;

constexpr size_t kMaximumNodes = 256;
constexpr size_t kMaximumDepth = 24;
constexpr size_t kMaximumQueryLength = 64;
constexpr std::string_view kSearchName = "Search the catalog";
constexpr std::string_view kInitialQuery = "Stationery";
constexpr std::string_view kResultsName = "Catalog results";
constexpr std::string_view kResultName = "Atlas notebook";
constexpr std::string_view kPanelName = "Atlas notebook preview";
constexpr std::string_view kPanelActionName = "View details";
constexpr std::string_view kDetailHeading = "Atlas notebook";

bool Available(const ui::AXNode& node) {
  return node.id() > 0 && !node.IsInvisibleOrIgnored() &&
         node.data().GetRestriction() == ax::mojom::Restriction::kNone &&
         node.HasState(State::kFocusable);
}

struct ScanState {
  CatalogProjection result;
  size_t field_count = 0;
  size_t region_count = 0;
  size_t result_count = 0;
  size_t panel_count = 0;
  size_t panel_action_count = 0;
  size_t heading_count = 0;
  size_t panel_heading_count = 0;
  int32_t result_target = 0;
  int32_t panel_target = 0;
  bool invalid = false;
};

bool Visit(const ui::AXNode& node,
           bool in_results,
           bool in_panel,
           size_t depth,
           size_t& remaining,
           ScanState& scan) {
  if (!remaining || depth > kMaximumDepth ||
      node.HasStringAttribute(StringAttribute::kChildTreeId)) {
    return false;
  }
  --remaining;
  if (node.data().IsInvisible()) {
    return true;
  }

  // Ignored wrappers can contain real controls. Walk through them but do not
  // trust their names or roles as page evidence.
  const bool ignored = node.IsIgnored();
  const Role role = ignored ? Role::kNone : node.GetRole();
  if (role == Role::kSearchBox) return false;
  if (role == Role::kTextField) {
    ++scan.field_count;
    if (scan.field_count != 1 || in_results || in_panel || !Available(node) ||
        node.HasState(State::kProtected) ||
        node.GetNameUTF8() != kSearchName ||
        !node.HasStringAttribute(StringAttribute::kValue)) {
      scan.invalid = true;
    } else {
      scan.result.field = node.id();
      const auto& query = node.GetStringAttribute(StringAttribute::kValue);
      if (query.size() > kMaximumQueryLength) {
        scan.invalid = true;
      } else {
        scan.result.query_is_stationery = query == kInitialQuery;
        scan.result.query_is_atlas = query == "Atlas";
        if (!scan.result.query_is_stationery && !scan.result.query_is_atlas) {
          scan.invalid = true;
        }
      }
    }
  }

  if (role == Role::kRegion && node.GetNameUTF8() == kResultsName) {
    ++scan.region_count;
    if (in_panel || scan.region_count != 1 || node.id() <= 0 ||
        node.IsInvisibleOrIgnored()) {
      scan.invalid = true;
    } else {
      scan.result.region = node.id();
      scan.result.busy = node.GetBoolAttribute(ax::mojom::BoolAttribute::kBusy);
      in_results = true;
    }
  }

  if (role == Role::kDialog && node.GetNameUTF8() == kPanelName) {
    ++scan.panel_count;
    if (node.id() <= 0 || in_results || in_panel) {
      scan.invalid = true;
    } else {
      in_panel = true;
    }
  }

  if (role == Role::kButton && in_results &&
      node.GetNameUTF8() == kResultName) {
    ++scan.result_count;
    if (Available(node)) {
      scan.result_target = node.id();
    } else {
      scan.invalid = true;
    }
  }

  if (role == Role::kButton && in_panel &&
      node.GetNameUTF8() == kPanelActionName) {
    ++scan.panel_action_count;
    if (Available(node)) {
      scan.panel_target = node.id();
    } else {
      scan.invalid = true;
    }
  }

  if (role == Role::kHeading && node.GetNameUTF8() == kDetailHeading) {
    if (in_panel) {
      ++scan.panel_heading_count;
    } else {
      ++scan.heading_count;
    }
    if (node.id() <= 0) {
      scan.invalid = true;
    } else {
      scan.result.heading = node.id();
    }
  }

  if (node.GetChildCount() > remaining) {
    return false;
  }
  for (size_t i = 0; i < node.GetChildCount(); ++i) {
    const auto* child = node.GetChildAtIndex(i);
    if (!child ||
        !Visit(*child, in_results, in_panel, depth + 1, remaining, scan)) {
      return false;
    }
  }
  return true;
}

}  // namespace

std::optional<CatalogProjection> ProjectCatalog(const ui::AXNode& root) {
  if (!root.tree() || root.GetRole() != Role::kRootWebArea) {
    return std::nullopt;
  }

  ScanState scan;
  size_t remaining = kMaximumNodes;
  if (!Visit(root, false, false, 0, remaining, scan) || scan.invalid) {
    return std::nullopt;
  }
  scan.result.focus_id = root.tree()->data().focus_id;
  scan.result.heading_is_atlas_notebook =
      scan.heading_count + scan.panel_heading_count == 1;

  if (scan.heading_count > 1 || scan.panel_count > 1 ||
      scan.panel_heading_count > 1 ||
      (scan.heading_count && scan.panel_heading_count) ||
      scan.result_count > 1 ||
      scan.panel_action_count > 1) {
    scan.result.phase = CatalogProjection::Phase::kAmbiguous;
    scan.result.target = 0;
    return scan.result;
  }

  if (scan.heading_count == 1 && !scan.field_count && !scan.region_count &&
      !scan.panel_count) {
    scan.result.phase = CatalogProjection::Phase::kDetail;
    return scan.result;
  }

  if (scan.heading_count || scan.field_count != 1 || scan.region_count != 1) {
    return std::nullopt;
  }

  if (scan.panel_count == 1) {
    if (scan.result_count != 1 || scan.panel_heading_count != 1 || scan.panel_action_count != 1 ||
        !scan.result.query_is_atlas || scan.result.busy) {
      return std::nullopt;
    }
    scan.result.phase = CatalogProjection::Phase::kPanel;
    scan.result.target = scan.panel_target;
    scan.result.results_complete = !scan.result.busy;
    return scan.result;
  }

  if (!scan.result.query_is_atlas) {
    if (!scan.result.query_is_stationery || scan.result.busy || scan.result_count) {
      return std::nullopt;
    }
    scan.result.phase = CatalogProjection::Phase::kSearch;
    return scan.result;
  }
  if (scan.result.busy) {
    scan.result.phase = CatalogProjection::Phase::kPending;
    return scan.result;
  }
  if (scan.result_count != 1) {
    return std::nullopt;
  }
  scan.result.phase = CatalogProjection::Phase::kResults;
  scan.result.target = scan.result_target;
  scan.result.results_complete = true;
  return scan.result;
}

}  // namespace magican::live_automation
