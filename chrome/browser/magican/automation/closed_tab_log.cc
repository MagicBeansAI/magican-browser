// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/closed_tab_log.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace magican::automation {

ClosedTabLog::ClosedTabLog() = default;
ClosedTabLog::~ClosedTabLog() = default;

void ClosedTabLog::NoteTracked(const std::string& lane,
                               TabKey handle,
                               const std::string& target_id,
                               base::TimeTicks now,
                               ClockFor clock_for) {
  if (lane.empty() || target_id.empty()) {
    return;
  }
  ReclaimIdle(now, clock_for);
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
    handle_lane_[handle].insert(lane);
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
                         /*handle_owned=*/true});
  handle_lane_[handle].insert(lane);
  MarkHandleOwned(state, handle);
  Touch(state, now);
}

void ClosedTabLog::NoteLiveId(TabKey handle,
                              const std::string& target_id,
                              base::TimeTicks now) {
  if (target_id.empty()) {
    return;
  }
  const auto found = handle_lane_.find(handle);
  if (found == handle_lane_.end()) {
    return;
  }
  // Copied: eviction may drop a lane from the set while this runs.
  const std::vector<std::string> lanes(found->second.begin(),
                                       found->second.end());
  for (const std::string& lane : lanes) {
    Lane* state = Find(lane);
    if (!state) {
      ReleaseHandleLane(handle, lane);
      continue;
    }
    bool known = false;
    bool owned = false;
    for (const Id& id : state->ids) {
      if (id.target_id == target_id) {
        known = true;
        break;
      }
      if (id.handle == handle && id.handle_owned) {
        owned = true;
      }
    }
    if (known) {
      // Already tracked. A swap writes nothing into the closed list.
      Touch(*state, now);
      continue;
    }
    // A lane that released the handle does not collect ids for it.
    if (!owned) {
      continue;
    }
    bool room = true;
    while (state->ids.size() >= kMaxTrackedIds) {
      if (!EvictOne(lane, *state)) {
        room = false;
        break;
      }
    }
    if (!room) {
      continue;
    }
    state->ids.push_back(Id{target_id, handle, /*closed=*/false,
                            /*handle_owned=*/true});
    handle_lane_[handle].insert(lane);
    Touch(*state, now);
  }
}

void ClosedTabLog::NoteHandleClosed(TabKey handle, base::TimeTicks now) {
  const auto found = handle_lane_.find(handle);
  if (found == handle_lane_.end()) {
    return;
  }
  const std::vector<std::string> lanes(found->second.begin(),
                                       found->second.end());
  for (const std::string& lane : lanes) {
    Lane* state = Find(lane);
    if (!state) {
      ReleaseHandleLane(handle, lane);
      continue;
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
}

void ClosedTabLog::NoteReleased(TabKey handle) {
  const auto found = handle_lane_.find(handle);
  if (found == handle_lane_.end()) {
    return;
  }
  const std::vector<std::string> lanes(found->second.begin(),
                                       found->second.end());
  for (const std::string& lane : lanes) {
    Lane* state = Find(lane);
    if (!state) {
      ReleaseHandleLane(handle, lane);
      continue;
    }
    for (Id& id : state->ids) {
      if (id.handle == handle) {
        id.handle_owned = false;
      }
    }
  }
}

ClosedTabLog::PinResult ClosedTabLog::Pin(const std::string& lane,
                                          const std::string& target_id,
                                          base::TimeTicks now,
                                          ClockFor clock_for) {
  PinResult result;
  if (lane.empty()) {
    result.reason = "unbound";
    return result;
  }
  ReclaimIdle(now, clock_for);
  if (!Find(lane)) {
    result.reason = "unbound";
    return result;
  }
  Lane& state = *Find(lane);
  Id* found = nullptr;
  int pins = 0;
  for (Id& id : state.ids) {
    pins += static_cast<int>(id.generations.size());
    if (id.target_id == target_id) {
      found = &id;
    }
  }
  if (!found) {
    result.reason = "untracked";
    return result;
  }
  if (pins >= static_cast<int>(kMaxPins) ||
      next_generation_ == std::numeric_limits<int>::max()) {
    result.reason = "full";
    return result;
  }
  const int generation = next_generation_++;
  found->generations.push_back(generation);
  result.pinned = true;
  result.generation = generation;
  Touch(state, now);
  return result;
}

ClosedTabLog::UnpinResult ClosedTabLog::Unpin(const std::string& lane,
                                              const std::string& target_id,
                                              int generation,
                                              base::TimeTicks now,
                                              ClockFor clock_for) {
  UnpinResult result;
  result.reason = "generation";
  if (lane.empty()) {
    return result;
  }
  ReclaimIdle(now, clock_for);
  Lane* state = Find(lane);
  if (!state) {
    return result;
  }
  for (Id& id : state->ids) {
    if (id.target_id != target_id) {
      continue;
    }
    if (std::erase(id.generations, generation) == 0) {
      continue;
    }
    result.unpinned = true;
    result.reason.clear();
    Touch(*state, now);
    return result;
  }
  return result;
}

std::vector<std::string> ClosedTabLog::ClosedTabs(const std::string& lane,
                                                  base::TimeTicks now,
                                                  ClockFor clock_for) {
  if (lane.empty()) {
    return {};
  }
  ReclaimIdle(now, clock_for);
  Lane* state = Find(lane);
  if (!state) {
    return {};
  }
  Touch(*state, now);
  return state->closed;
}

void ClosedTabLog::ReclaimIdle(base::TimeTicks now, ClockFor clock_for) {
  std::vector<std::string> names;
  names.reserve(lanes_.size());
  for (const auto& entry : lanes_) {
    names.push_back(entry.first);
  }
  for (const std::string& name : names) {
    ReclaimIfIdle(name, now, clock_for(name));
  }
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
  std::vector<TabKey> handles;
  handles.reserve(handle_lane_.size());
  for (const auto& entry : handle_lane_) {
    handles.push_back(entry.first);
  }
  for (TabKey handle : handles) {
    ReleaseHandleLane(handle, lane);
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
    if (!id.generations.empty() || id.handle_owned) {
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
  ReleaseHandleLane(handle, lane);
}

void ClosedTabLog::ReleaseHandleLane(TabKey handle, const std::string& lane) {
  const auto it = handle_lane_.find(handle);
  if (it == handle_lane_.end()) {
    return;
  }
  it->second.erase(lane);
  if (it->second.empty()) {
    handle_lane_.erase(it);
  }
}

void ClosedTabLog::Touch(Lane& state, base::TimeTicks now) {
  if (now > state.touched) {
    state.touched = now;
  }
}

}  // namespace magican::automation
