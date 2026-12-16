// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/report_projection.h"

#include <charconv>
#include <string_view>

#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/accessibility/ax_node.h"
#include "ui/accessibility/ax_tree.h"

namespace magican::live_automation {
namespace {

using ax::mojom::Role;
using ax::mojom::State;
using ax::mojom::StringAttribute;

constexpr size_t kMaximumQueryLength = 64;
constexpr std::string_view kQueryGenerationPrefix = "Query generation ";
constexpr std::string_view kResultsGenerationPrefix = "Results generation ";

std::optional<uint64_t> ParseGeneration(std::string_view text,
                                       std::string_view prefix,
                                       std::string_view suffix = {}) {
  if (!text.starts_with(prefix) || !text.ends_with(suffix) ||
      text.size() <= prefix.size() + suffix.size()) {
    return std::nullopt;
  }
  const auto digits = text.substr(prefix.size(),
                                  text.size() - prefix.size() - suffix.size());
  if (digits.empty() || digits.front() == '0') {
    return std::nullopt;
  }
  uint64_t generation = 0;
  const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(),
                                      generation);
  if (parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size() ||
      !generation) {
    return std::nullopt;
  }
  return generation;
}

bool Available(const ui::AXNode& node) {
  return node.id() > 0 && !node.IsInvisibleOrIgnored() &&
         node.data().GetRestriction() == ax::mojom::Restriction::kNone &&
         node.HasState(State::kFocusable);
}

bool Visit(const ui::AXNode& node,
           bool in_results,
           size_t depth,
           size_t& remaining,
           ReportProjection& out) {
  if (!remaining || depth > 24 ||
      node.HasStringAttribute(StringAttribute::kChildTreeId)) {
    return false;
  }
  --remaining;
  const auto role = node.GetRole();
  if (role == Role::kSearchBox || role == Role::kTextField) {
    if (out.field || in_results || !Available(node) ||
        node.HasState(State::kProtected) ||
        node.GetNameUTF8() != "Find a report" ||
        !node.HasStringAttribute(StringAttribute::kValue)) {
      return false;
    }
    out.field = node.id();
    const auto& query = node.GetStringAttribute(StringAttribute::kValue);
    if (query.size() > kMaximumQueryLength ||
        !node.HasStringAttribute(StringAttribute::kDescription)) {
      return false;
    }
    out.matches = query == "Q4";
    const auto generation = ParseGeneration(
        node.GetStringAttribute(StringAttribute::kDescription),
        kQueryGenerationPrefix);
    if (!generation) {
      return false;
    }
    out.query_generation = *generation;
  } else if (role == Role::kRegion &&
             node.GetNameUTF8().starts_with(kResultsGenerationPrefix)) {
    if (out.region || node.id() <= 0 || node.IsInvisibleOrIgnored()) {
      return false;
    }
    out.region = node.id();
    out.busy = node.GetBoolAttribute(ax::mojom::BoolAttribute::kBusy);
    const auto& name = node.GetNameUTF8();
    const auto completed_generation = ParseGeneration(
        name, kResultsGenerationPrefix, " complete");
    if (completed_generation) {
      out.results_generation = *completed_generation;
      out.results_complete = true;
    } else {
      const auto pending = ParseGeneration(name, kResultsGenerationPrefix,
                                           " pending");
      if (!pending) {
        return false;
      }
      out.results_generation = *pending;
    }
    in_results = true;
  } else if (role == Role::kButton && in_results) {
    if (out.count == out.rows.size() || !Available(node)) {
      return false;
    }
    const auto& name = node.GetNameUTF8();
    if (name != "Open Q4 report 3" && name != "Open Q4 report 4") {
      return false;
    }
    out.rows[out.count++] = {name.back() == '4' ? 4u : 3u, node.id()};
  }
  if (node.GetChildCount() > remaining) {
    return false;
  }
  for (size_t i = 0; i < node.GetChildCount(); ++i) {
    const auto* child = node.GetChildAtIndex(i);
    if (!child || !Visit(*child, in_results, depth + 1, remaining, out)) {
      return false;
    }
  }
  return true;
}

}  // namespace

std::optional<ReportProjection> ProjectReports(const ui::AXNode& root) {
  ReportProjection result;
  size_t remaining = 256;
  if (!root.tree() || root.GetRole() != Role::kRootWebArea ||
      !Visit(root, false, 0, remaining, result) || !result.field ||
      !result.region) {
    return std::nullopt;
  }
  result.focus_id = root.tree()->data().focus_id;
  result.results_complete = result.results_complete && !result.busy &&
                            result.results_generation == result.query_generation;
  return result;
}

}  // namespace magican::live_automation
