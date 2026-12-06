// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_observation_fence.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "chrome/browser/magican/apps_owner/macos_action_request.h"
#include "chrome/browser/magican/credential/credential_policy.h"

namespace magican::apps_owner {
namespace {

bool MenuRole(std::string_view role) {
  return role == "AXMenuBar" || role == "AXMenuBarItem" || role == "AXMenu" ||
         role == "AXMenuItem";
}

std::string Normalize(std::string_view text) {
  std::string normalized;
  for (char c : text) {
    if (base::IsAsciiAlphaNumeric(c)) {
      normalized.push_back(base::ToLowerASCII(c));
    }
  }
  return normalized;
}

bool SecureMarker(std::string_view text) {
  const auto normalized = Normalize(text);
  return normalized.contains("axsecuretextfield") ||
         normalized.contains("securetextfield") ||
         normalized.contains("password") ||
         normalized.contains("passwordmanager");
}

struct Node {
  std::string_view line;
  std::string_view index;
  std::string_view role;
  size_t indent;

  std::string Identity() const {
    return index.empty() ? std::string(role)
                         : base::StrCat({"[", index, "] ", role});
  }
};

std::optional<Node> ParseNode(std::string_view line) {
  const auto trimmed = base::TrimWhitespaceASCII(line, base::TRIM_LEADING);
  if (!trimmed.starts_with("- ")) {
    return std::nullopt;
  }
  auto rest = trimmed.substr(2);
  std::string_view index;
  if (rest.starts_with('[')) {
    const auto end = rest.find("] ");
    if (end == std::string_view::npos || end == 1) {
      return std::nullopt;
    }
    index = rest.substr(1, end - 1);
    if (!std::ranges::all_of(index, base::IsAsciiDigit<char>)) {
      return std::nullopt;
    }
    rest.remove_prefix(end + 2);
  }
  rest = base::TrimWhitespaceASCII(rest, base::TRIM_LEADING);
  const auto role = rest.substr(0, rest.find_first_of(base::kWhitespaceASCII));
  if (role.empty()) {
    return std::nullopt;
  }
  return Node{trimmed, index, role, line.size() - trimmed.size()};
}

bool ProtectedValue(const base::Value& value);

bool ProtectedDict(const base::DictValue& value) {
  const auto* role = value.FindString("role");
  const bool menu = role && MenuRole(*role);
  for (const auto [key, field] : value) {
    if (SecureMarker(key)) {
      return true;
    }
    if (field.is_bool() && field.GetBool()) {
      const auto normalized = Normalize(key);
      if (normalized == "issecure" || normalized == "secure") {
        return true;
      }
    }
    if ((!menu || !field.is_string()) && ProtectedValue(field)) {
      return true;
    }
  }
  return false;
}

bool ProtectedValue(const base::Value& value) {
  if (const auto* dict = value.GetIfDict()) {
    return ProtectedDict(*dict);
  }
  if (const auto* list = value.GetIfList()) {
    return std::ranges::any_of(*list, &ProtectedValue);
  }
  if (const auto* text = value.GetIfString()) {
    for (auto line : base::SplitStringPiece(*text, "\n", base::KEEP_WHITESPACE,
                                            base::SPLIT_WANT_NONEMPTY)) {
      const auto node = ParseNode(line);
      if ((!node || node->index.empty() || !MenuRole(node->role)) &&
          SecureMarker(line)) {
        return true;
      }
    }
  }
  return false;
}

std::optional<size_t> FindUnique(const std::vector<Node>& nodes,
                                 uint32_t index) {
  const auto text = base::NumberToString(index);
  std::optional<size_t> result;
  for (size_t i = 0; i < nodes.size(); ++i) {
    if (nodes[i].index == text) {
      if (result) {
        return std::nullopt;
      }
      result = i;
    }
  }
  return result;
}

std::optional<std::string> ElementFence(const std::vector<Node>& nodes,
                                        uint32_t index) {
  const auto position = FindUnique(nodes, index);
  if (!position || MenuRole(nodes[*position].role)) {
    return std::nullopt;
  }
  std::vector<std::string> lines;
  const auto& target = nodes[*position];
  size_t threshold = target.indent;
  for (size_t i = *position; i > 0 && threshold > 0; --i) {
    const auto& ancestor = nodes[i - 1];
    if (ancestor.indent >= threshold) {
      continue;
    }
    if (MenuRole(ancestor.role)) {
      return std::nullopt;
    }
    lines.push_back(ancestor.Identity());
    threshold = ancestor.indent;
  }
  std::ranges::reverse(lines);
  lines.emplace_back(target.line);
  return base::JoinString(lines, "\n");
}

std::optional<std::string> WindowFence(const std::vector<Node>& nodes) {
  const auto position = FindUnique(nodes, 0);
  if (!position || nodes[*position].role != "AXWindow") {
    return std::nullopt;
  }
  const auto& window = nodes[*position];
  std::vector<std::string> lines{window.Identity()};
  std::optional<size_t> child_indent;
  for (size_t i = *position + 1; i < nodes.size(); ++i) {
    const auto& child = nodes[i];
    if (child.indent <= window.indent) {
      break;
    }
    if (!child_indent) {
      child_indent = child.indent;
    }
    if (child.indent == *child_indent && !MenuRole(child.role)) {
      lines.emplace_back(child.role);
    }
  }
  return base::JoinString(lines, "\n");
}

std::optional<std::string> Fence(const base::DictValue& observation,
                                  const std::vector<uint32_t>& indexes) {
  const auto* tree = observation.FindString("tree_markdown");
  if (!tree || tree->contains('\0')) {
    return std::nullopt;
  }
  std::vector<Node> nodes;
  for (auto line : base::SplitStringPiece(*tree, "\n", base::KEEP_WHITESPACE,
                                          base::SPLIT_WANT_NONEMPTY)) {
    if (line.ends_with('\r')) {
      line.remove_suffix(1);
    }
    if (const auto node = ParseNode(line)) {
      nodes.push_back(*node);
    }
  }
  if (indexes.empty()) {
    return WindowFence(nodes);
  }
  std::vector<std::string> fences;
  for (const auto index : indexes) {
    auto fence = ElementFence(nodes, index);
    if (!fence) {
      return std::nullopt;
    }
    fences.push_back(std::move(*fence));
  }
  return base::JoinString(fences, std::string_view("\n\0\n", 3));
}

const base::DictValue* FindElement(const base::ListValue& elements,
                                    uint32_t index) {
  const base::DictValue* result = nullptr;
  for (const auto& value : elements) {
    const auto* element = value.GetIfDict();
    if (element &&
        element->FindDouble("element_index") == static_cast<double>(index)) {
      if (result) {
        return nullptr;
      }
      result = element;
    }
  }
  return result;
}

const base::DictValue* FindTarget(const base::ListValue& elements,
                                   uint32_t index) {
  const auto* element = FindElement(elements, index);
  const auto* role = element ? element->FindString("role") : nullptr;
  return role && !MenuRole(*role) ? element : nullptr;
}

std::optional<std::array<double, 4>> Frame(const base::DictValue* element) {
  const auto* frame = element ? element->FindDict("frame") : nullptr;
  if (!frame) {
    return std::nullopt;
  }
  const auto x = frame->FindDouble("x");
  const auto y = frame->FindDouble("y");
  const auto width = frame->FindDouble("w");
  const auto height = frame->FindDouble("h");
  if (!x || !y || !width || !height || *width < 2 || *height < 2 ||
      !std::isfinite(*x) || !std::isfinite(*y) || !std::isfinite(*width) ||
      !std::isfinite(*height)) {
    return std::nullopt;
  }
  return std::array{*x, *y, *width, *height};
}

bool UpdateDrag(const base::ListValue& elements, MacosActionRequest& request) {
  const auto* window_element = FindElement(elements, 0);
  const auto* role = window_element ? window_element->FindString("role")
                                     : nullptr;
  const auto window = Frame(window_element);
  if (!role || *role != "AXWindow" || !window) {
    return false;
  }
  const double scale = static_cast<double>(request.drag_scale_millis) / 1000.0;
  const auto centre = [&](uint32_t index)
      -> std::optional<std::pair<double, double>> {
    const auto frame = Frame(FindTarget(elements, index));
    if (!frame) {
      return std::nullopt;
    }
    const double x = ((*frame)[0] + (*frame)[2] / 2.0 - (*window)[0]) * scale;
    const double y = ((*frame)[1] + (*frame)[3] / 2.0 - (*window)[1]) * scale;
    if (!std::isfinite(x) || !std::isfinite(y) || x < 0 || y < 0 ||
        x >= (*window)[2] * scale || y >= (*window)[3] * scale) {
      return std::nullopt;
    }
    return std::pair(std::round(x), std::round(y));
  };
  const auto from = centre(request.element_indexes[0]);
  const auto to = centre(request.element_indexes[1]);
  if (!from || !to) {
    return false;
  }
  request.arguments.Set("from_x", from->first);
  request.arguments.Set("from_y", from->second);
  request.arguments.Set("to_x", to->first);
  request.arguments.Set("to_y", to->second);
  return true;
}

}  // namespace

bool MacosObservationHasProtectedContent(const base::DictValue& observation) {
  return ProtectedDict(observation);
}

bool RebindMacosActionToObservation(const base::DictValue& observation,
                                    MacosActionRequest& request) {
  if (MacosObservationHasProtectedContent(observation)) {
    return false;
  }
  const auto fence = Fence(observation, request.element_indexes);
  if (!fence || request.observation_fence_digest !=
                    base::StrCat(
                        {"blake3:", credential::Blake3DocumentHex(*fence)})) {
    return false;
  }
  if (request.element_indexes.empty()) {
    return true;
  }
  const auto* snapshot = observation.FindString("snapshot_id");
  const auto* elements = observation.FindList("elements");
  if (!snapshot || snapshot->size() != 9 || !snapshot->starts_with('s') ||
      !base::ContainsOnlyChars(std::string_view(*snapshot).substr(1),
                               "0123456789abcdef") ||
      !elements) {
    return false;
  }
  if (request.element_indexes.size() == 2) {
    return UpdateDrag(*elements, request);
  }
  const uint32_t index = request.element_indexes.front();
  const auto* target = FindTarget(*elements, index);
  const auto* token = target ? target->FindString("element_token") : nullptr;
  if (!token ||
      *token != base::StrCat({*snapshot, ":", base::NumberToString(index)})) {
    return false;
  }
  request.arguments.Set("element_token", *token);
  return true;
}

}  // namespace magican::apps_owner
