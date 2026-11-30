// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/lane_registry.h"

#include <algorithm>

#include "base/check_op.h"

namespace magican::automation {

LaneRegistry::Lane::Lane() = default;
LaneRegistry::Lane::Lane(const Lane&) = default;
LaneRegistry::Lane& LaneRegistry::Lane::operator=(const Lane&) = default;
LaneRegistry::Lane::~Lane() = default;

LaneRegistry::CloseResult::CloseResult() = default;
LaneRegistry::CloseResult::CloseResult(const CloseResult&) = default;
LaneRegistry::CloseResult& LaneRegistry::CloseResult::operator=(
    const CloseResult&) = default;
LaneRegistry::CloseResult::~CloseResult() = default;

LaneRegistry::LaneRegistry() = default;
LaneRegistry::~LaneRegistry() = default;

LaneRegistry::Lane* LaneRegistry::FindLane(const std::string& lane) {
  auto it = lanes_.find(lane);
  return it == lanes_.end() ? nullptr : &it->second;
}

const LaneRegistry::Lane* LaneRegistry::FindLane(
    const std::string& lane) const {
  auto it = lanes_.find(lane);
  return it == lanes_.end() ? nullptr : &it->second;
}

bool LaneRegistry::Own(const std::string& lane, TabKey tab) {
  // A tab belongs to one lane at most.
  if (std::optional<std::string> current = LaneOf(tab);
      current && *current != lane) {
    return false;
  }
  if (lanes_[lane].owned.insert(tab).second) {
    control_.emplace(tab, Control::kAgent);
  }
  return true;
}

bool LaneRegistry::Bind(const std::string& lane, TabKey tab) {
  if (std::optional<std::string> current = LaneOf(tab);
      current && *current != lane) {
    return false;
  }
  Lane& state = lanes_[lane];
  state.bound = tab;
  state.owned.insert(tab);
  control_.emplace(tab, Control::kAgent);
  return true;
}

std::optional<std::string> LaneRegistry::ClaimPopup(TabKey opener,
                                                    TabKey popup) {
  std::optional<std::string> lane = LaneOf(opener);
  if (!lane || LaneOf(popup)) {
    return std::nullopt;
  }
  Own(*lane, popup);
  // A tab the user opened from a tab they hold is theirs to drive too.
  if (std::optional<Control> opener_control = GetControl(opener)) {
    control_.insert_or_assign(popup, *opener_control);
  }
  return lane;
}

void LaneRegistry::DropTab(TabKey tab) {
  for (auto it = lanes_.begin(); it != lanes_.end();) {
    Lane& lane = it->second;
    lane.owned.erase(tab);
    if (lane.bound == tab) {
      lane.bound.reset();
    }
    // A lane with no tabs and no connection is gone.
    if (lane.owned.empty() && lane.live_connections == 0) {
      it = lanes_.erase(it);
    } else {
      ++it;
    }
  }
  control_.erase(tab);
}

bool LaneRegistry::IsOwned(const std::string& lane, TabKey tab) const {
  const Lane* state = FindLane(lane);
  return state && state->owned.contains(tab);
}

std::vector<TabKey> LaneRegistry::OwnedTabs(const std::string& lane) const {
  const Lane* state = FindLane(lane);
  if (!state) {
    return {};
  }
  return std::vector<TabKey>(state->owned.begin(), state->owned.end());
}

std::optional<TabKey> LaneRegistry::BoundTab(const std::string& lane) const {
  const Lane* state = FindLane(lane);
  return state ? state->bound : std::nullopt;
}

std::optional<std::string> LaneRegistry::LaneOf(TabKey tab) const {
  for (const auto& [name, lane] : lanes_) {
    if (lane.owned.contains(tab)) {
      return name;
    }
  }
  return std::nullopt;
}

void LaneRegistry::AddConnection(const std::string& lane) {
  ++lanes_[lane].live_connections;
}

int LaneRegistry::RemoveConnection(const std::string& lane) {
  Lane* state = FindLane(lane);
  if (!state) {
    return 0;
  }
  DCHECK_GT(state->live_connections, 0);
  state->live_connections = std::max(0, state->live_connections - 1);
  const int left = state->live_connections;
  if (left == 0 && state->owned.empty()) {
    lanes_.erase(lane);
  }
  return left;
}

int LaneRegistry::LiveConnections(const std::string& lane) const {
  const Lane* state = FindLane(lane);
  return state ? state->live_connections : 0;
}

std::optional<Control> LaneRegistry::GetControl(TabKey tab) const {
  auto it = control_.find(tab);
  if (it == control_.end()) {
    return std::nullopt;
  }
  return it->second;
}

void LaneRegistry::SetControl(TabKey tab, Control control) {
  if (LaneOf(tab)) {
    control_.insert_or_assign(tab, control);
  }
}

LaneRegistry::CloseResult LaneRegistry::CloseLane(const std::string& lane,
                                                  bool keep_tabs) {
  CloseResult result;
  Lane* state = FindLane(lane);
  if (!state) {
    return result;
  }
  result.bound_tab = state->bound;
  result.owned.assign(state->owned.begin(), state->owned.end());
  std::set<TabKey> closing;
  if (!keep_tabs) {
    for (TabKey tab : state->owned) {
      // The bound owner tab and any tab the user holds stay open: closing
      // is a write the user-control gate refuses (spec G3).
      if (tab != state->bound && GetControl(tab) != Control::kUser) {
        result.to_close.push_back(tab);
        closing.insert(tab);
      }
    }
  }
  // Tabs handed to the user leave the lane now. Tabs to close stay owned
  // until the caller drops them, so a close that could not be requested can
  // be retried (spec O10, cdp_proxy.rs:745-817 retains ownership on
  // failure).
  for (TabKey tab : state->owned) {
    if (!closing.contains(tab)) {
      control_.erase(tab);
    }
  }
  state->owned = std::move(closing);
  state->bound.reset();
  if (state->live_connections == 0 && state->owned.empty()) {
    lanes_.erase(lane);
  }
  return result;
}

}  // namespace magican::automation
