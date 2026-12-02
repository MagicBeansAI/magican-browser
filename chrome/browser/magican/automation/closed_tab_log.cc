// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/closed_tab_log.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace magican::automation {

void ClosedTabLog::NoteTracked(const std::string& lane,
                               TabKey handle,
                               const std::string& target_id,
                               base::TimeTicks now,
                               Clock clock) {
  if (lane.empty() || target_id.empty()) {
    return;
  }
  ReclaimIfIdle(lane, now, clock);
  const bool created = !lanes_.contains(lane);
  Lane& state = lanes_[lane];
  if (created) {
    state.touched = now;
  }
  for (Id& id : state.ids) {
    if (id.target_id != target_id) {
      continue;
    }
    const TabKey previous = id.handle;
    id.handle = handle;
    handle_lane_[handle] = lane;
    // The lane has this handle again, so its earlier ids stay too.
    MarkHandleOwned(state, handle);
    if (previous != handle) {
      ForgetHandleIfGone(lane, previous);
    }
    Touch(state, now);
    return;
  }
  while (state.ids.size() >= kMaxTrackedIds) {
    if (!EvictOne(lane, state)) {
      if (created) {
        DropLane(lane);
      }
      return;
    }
  }
  state.ids.push_back(Id{target_id, handle, /*closed=*/false,
                         /*pinned=*/false, /*handle_owned=*/true,
                         /*generation=*/0});
  handle_lane_[handle] = lane;
  MarkHandleOwned(state, handle);
  Touch(state, now);
}

void ClosedTabLog::NoteLiveId(TabKey handle,
                              const std::string& target_id,
                              base::TimeTicks now) {
  if (target_id.empty()) {
    return;
  }
  const auto lane_name = handle_lane_.find(handle);
  if (lane_name == handle_lane_.end()) {
    return;
  }
  Lane* state = Find(lane_name->second);
  if (!state) {
    handle_lane_.erase(handle);
    return;
  }
  bool owned = false;
  for (const Id& id : state->ids) {
    if (id.target_id == target_id) {
      // Already tracked. A swap writes nothing into the closed list.
      Touch(*state, now);
      return;
    }
    if (id.handle == handle && id.handle_owned) {
      owned = true;
    }
  }
  while (state->ids.size() >= kMaxTrackedIds) {
    if (!EvictOne(lane_name->second, *state)) {
      return;
    }
  }
  state->ids.push_back(Id{target_id, handle, /*closed=*/false,
                          /*pinned=*/false, owned, /*generation=*/0});
  Touch(*state, now);
}

void ClosedTabLog::NoteHandleClosed(TabKey handle, base::TimeTicks now) {
  const auto lane_name = handle_lane_.find(handle);
  if (lane_name == handle_lane_.end()) {
    return;
  }
  Lane* state = Find(lane_name->second);
  if (!state) {
    handle_lane_.erase(handle);
    return;
  }
  bool recorded = false;
  for (Id& id : state->ids) {
    if (id.handle != handle || id.closed) {
      continue;
    }
    id.closed = true;
    id.handle_owned = false;
    state->closed.push_back(id.target_id);
    recorded = true;
  }
  if (recorded) {
    Touch(*state, now);
  }
}

void ClosedTabLog::NoteReleased(TabKey handle) {
  const auto lane_name = handle_lane_.find(handle);
  if (lane_name == handle_lane_.end()) {
    return;
  }
  Lane* state = Find(lane_name->second);
  if (!state) {
    return;
  }
  for (Id& id : state->ids) {
    if (id.handle == handle) {
      id.handle_owned = false;
    }
  }
}

ClosedTabLog::PinResult ClosedTabLog::Pin(const std::string& lane,
                                          const std::string& target_id,
                                          base::TimeTicks now,
                                          Clock clock) {
  PinResult result;
  if (ReclaimIfIdle(lane, now, clock) || !Find(lane)) {
    result.reason = "unbound";
    return result;
  }
  Lane& state = *Find(lane);
  Id* found = nullptr;
  int pins = 0;
  for (Id& id : state.ids) {
    if (id.pinned) {
      ++pins;
    }
    if (id.target_id == target_id) {
      found = &id;
    }
  }
  if (!found) {
    result.reason = "untracked";
    return result;
  }
  if (found->pinned) {
    result.pinned = true;
    result.generation = found->generation;
    Touch(state, now);
    return result;
  }
  if (pins >= static_cast<int>(kMaxPins) ||
      next_generation_ == std::numeric_limits<int>::max()) {
    result.reason = "full";
    return result;
  }
  found->pinned = true;
  found->generation = next_generation_++;
  result.pinned = true;
  result.generation = found->generation;
  Touch(state, now);
  return result;
}

ClosedTabLog::UnpinResult ClosedTabLog::Unpin(const std::string& lane,
                                              const std::string& target_id,
                                              int generation,
                                              base::TimeTicks now,
                                              Clock clock) {
  UnpinResult result;
  result.reason = "generation";
  if (ReclaimIfIdle(lane, now, clock)) {
    return result;
  }
  Lane* state = Find(lane);
  if (!state) {
    return result;
  }
  for (Id& id : state->ids) {
    if (id.target_id != target_id || !id.pinned ||
        id.generation != generation) {
      continue;
    }
    id.pinned = false;
    id.generation = 0;
    result.unpinned = true;
    result.reason.clear();
    Touch(*state, now);
    return result;
  }
  return result;
}

std::vector<std::string> ClosedTabLog::ClosedTabs(const std::string& lane,
                                                  base::TimeTicks now,
                                                  Clock clock) {
  if (ReclaimIfIdle(lane, now, clock)) {
    return {};
  }
  Lane* state = Find(lane);
  if (!state) {
    return {};
  }
  Touch(*state, now);
  return state->closed;
}

bool ClosedTabLog::ReclaimIfIdle(const std::string& lane,
                                 base::TimeTicks now,
                                 Clock clock) {
  Lane* state = Find(lane);
  if (!state) {
    return true;
  }
  if (clock.run_is_open || clock.live_connections > 0) {
    return false;
  }
  if (now < state->touched || now - state->touched < kIdleReclaim) {
    return false;
  }
  DropLane(lane);
  return true;
}

void ClosedTabLog::DropLane(const std::string& lane) {
  for (auto it = handle_lane_.begin(); it != handle_lane_.end();) {
    if (it->second == lane) {
      it = handle_lane_.erase(it);
    } else {
      ++it;
    }
  }
  lanes_.erase(lane);
}

ClosedTabLog::Lane* ClosedTabLog::Find(const std::string& lane) {
  const auto it = lanes_.find(lane);
  return it == lanes_.end() ? nullptr : &it->second;
}

bool ClosedTabLog::EvictOne(const std::string& lane, Lane& state) {
  for (size_t i = 0; i < state.ids.size(); ++i) {
    const Id& id = state.ids[i];
    if (id.pinned || id.handle_owned) {
      continue;
    }
    const std::string target_id = id.target_id;
    const TabKey handle = id.handle;
    state.ids.erase(state.ids.begin() + static_cast<std::ptrdiff_t>(i));
    std::erase(state.closed, target_id);
    ForgetHandleIfGone(lane, handle);
    return true;
  }
  return false;
}

void ClosedTabLog::MarkHandleOwned(Lane& state, TabKey handle) {
  for (Id& id : state.ids) {
    // A closed id stays evictable once its pin is gone. Re-owning a live
    // handle must not pin a close that already happened under this key.
    if (id.handle == handle && !id.closed) {
      id.handle_owned = true;
    }
  }
}

void ClosedTabLog::ForgetHandleIfGone(const std::string& lane,
                                      TabKey handle) {
  const Lane* state = Find(lane);
  if (state) {
    for (const Id& id : state->ids) {
      if (id.handle == handle) {
        return;
      }
    }
  }
  const auto it = handle_lane_.find(handle);
  if (it != handle_lane_.end() && it->second == lane) {
    handle_lane_.erase(it);
  }
}

void ClosedTabLog::Touch(Lane& state, base::TimeTicks now) {
  if (now > state.touched) {
    state.touched = now;
  }
}

}  // namespace magican::automation
