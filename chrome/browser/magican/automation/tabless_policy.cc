// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/tabless_policy.h"

#include <algorithm>

#include "base/check_op.h"
#include "base/notreached.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "build/build_config.h"

namespace magican::automation::tabless {

// On by default on macOS (X1 T5 r1 I-2): the signed desktop app takes no
// launch flags, and T5's engine cutover (C1-approved, 4 Dec 03:30) sends
// Mac Headless runs to tab-less lanes and Headed runs to isolated visible
// lanes, both served only by the store this feature builds. Without it a
// normal desktop launch answers magican_unavailable for both. The store
// still exists only with chrome::features::kMagicanNativeAutomation (on by
// default; the host does), and --disable-features=MagicanTablessLanes turns
// it off. Off elsewhere: the Linux supervisor enables it in its argv until
// S6.
BASE_FEATURE(kMagicanTablessLanes,
             "MagicanTablessLanes",
#if BUILDFLAG(IS_MAC)
             base::FEATURE_ENABLED_BY_DEFAULT
#else
             base::FEATURE_DISABLED_BY_DEFAULT
#endif
);

namespace {

int ClampOrDefault(std::optional<int> value, int fallback, int lo, int hi) {
  if (!value || *value <= 0) {
    return fallback;
  }
  return std::clamp(*value, lo, hi);
}

}  // namespace

gfx::Size ClampSize(std::optional<int> width, std::optional<int> height) {
  return gfx::Size(
      ClampOrDefault(width, kDefaultWidth, kMinWidth, kMaxWidth),
      ClampOrDefault(height, kDefaultHeight, kMinHeight, kMaxHeight));
}

std::string PartitionName(int slot, bool isolated) {
  return base::StrCat({isolated ? kIsolatedPartitionPrefix : "slot",
                       base::NumberToString(slot)});
}

std::optional<std::string_view> IsolatedGrantRefusal(
    const IsolatedGrantRequest& request) {
  if (request.partition != kIsolatedPartitionValue) {
    return "unknown partition";
  }
  if (request.surface != kIsolatedSurface) {
    return "partition isolated needs surface own_window";
  }
  if (request.headless) {
    return kNoWindowRefusal;
  }
  if (!request.available) {
    return "isolated lanes are unavailable";
  }
  return std::nullopt;
}

std::string_view ReclaimReasonName(ReclaimReason reason) {
  switch (reason) {
    case ReclaimReason::kIdle:
      return "idle";
    case ReclaimReason::kOrphaned:
      return "orphaned";
    case ReclaimReason::kMemory:
      return "memory";
    case ReclaimReason::kLimit:
      return "limit";
  }
  NOTREACHED();
}

std::optional<std::string> BusiestLane(
    const std::map<std::string, size_t>& targets) {
  std::optional<std::string> busiest;
  size_t most = 0;
  // std::map iterates in name order, so the first maximum is the smallest
  // name.
  for (const auto& [lane, count] : targets) {
    if (!busiest || count > most) {
      busiest = lane;
      most = count;
    }
  }
  return busiest;
}

bool KeptThroughClose(bool user_held,
                      bool owned_by_lane,
                      std::optional<bool> ended_run_keep_tabs) {
  return user_held || !owned_by_lane || ended_run_keep_tabs.value_or(false);
}

NoticeDelivery DecideNoticeDelivery(bool current_drain,
                                    bool tab_present,
                                    bool same_contents,
                                    bool same_partition) {
  if (!current_drain) {
    return NoticeDelivery::kStaleDrain;
  }
  if (!tab_present) {
    return NoticeDelivery::kGone;
  }
  if (!same_contents) {
    return NoticeDelivery::kSwapped;
  }
  if (!same_partition) {
    return NoticeDelivery::kForeignPartition;
  }
  return NoticeDelivery::kClose;
}

CloseNotices::CloseNotices() = default;
CloseNotices::~CloseNotices() = default;

bool CloseNotices::Add(TabKey tab, base::TimeTicks now) {
  return deadlines_.try_emplace(tab, now + kCloseNoticeDelay).second;
}

std::vector<TabKey> CloseNotices::TakeDue(base::TimeTicks now) {
  std::vector<TabKey> due;
  for (auto it = deadlines_.begin(); it != deadlines_.end();) {
    if (it->second <= now) {
      due.push_back(it->first);
      it = deadlines_.erase(it);
    } else {
      ++it;
    }
  }
  return due;
}

std::optional<base::TimeTicks> CloseNotices::NextDeadline() const {
  std::optional<base::TimeTicks> next;
  for (const auto& [tab, deadline] : deadlines_) {
    if (!next || deadline < *next) {
      next = deadline;
    }
  }
  return next;
}

SlotPool::SlotPool(size_t size)
    : states_(size, State::kFree),
      isolated_(size, false),
      generations_(size, 0) {}

SlotPool::~SlotPool() = default;

std::optional<int> SlotPool::Reserve(const std::string& lane, bool isolated) {
  if (std::optional<int> held = SlotOf(lane)) {
    return held;
  }
  for (size_t i = 0; i < states_.size(); ++i) {
    if (states_[i] == State::kFree) {
      states_[i] = State::kHeld;
      isolated_[i] = isolated;
      ++generations_[i];
      lanes_[lane] = static_cast<int>(i);
      return static_cast<int>(i);
    }
  }
  return std::nullopt;
}

std::optional<int> SlotPool::SlotOf(const std::string& lane) const {
  auto it = lanes_.find(lane);
  if (it == lanes_.end()) {
    return std::nullopt;
  }
  return it->second;
}

std::optional<int> SlotPool::Release(const std::string& lane) {
  auto it = lanes_.find(lane);
  if (it == lanes_.end()) {
    return std::nullopt;
  }
  const int slot = it->second;
  lanes_.erase(it);
  DCHECK_EQ(states_[slot], State::kHeld);
  states_[slot] = State::kDraining;
  ++generations_[slot];
  return slot;
}

void SlotPool::FinishWipe(int slot, bool ok) {
  if (slot < 0 || static_cast<size_t>(slot) >= states_.size() ||
      states_[slot] != State::kDraining) {
    return;
  }
  states_[slot] = ok ? State::kFree : State::kRetired;
}

void SlotPool::Reset() {
  std::ranges::fill(states_, State::kFree);
  isolated_.assign(isolated_.size(), false);
  for (uint64_t& generation : generations_) {
    ++generation;
  }
  lanes_.clear();
}

bool SlotPool::IsDraining(int slot) const {
  return slot >= 0 && static_cast<size_t>(slot) < states_.size() &&
         states_[slot] == State::kDraining;
}

uint64_t SlotPool::Generation(int slot) const {
  return slot >= 0 && static_cast<size_t>(slot) < generations_.size()
             ? generations_[slot]
             : 0;
}

bool SlotPool::IsCurrentDrain(int slot, uint64_t generation) const {
  return IsDraining(slot) && generations_[slot] == generation;
}

bool SlotPool::IsIsolated(int slot) const {
  return slot >= 0 && static_cast<size_t>(slot) < isolated_.size() &&
         isolated_[slot];
}

size_t SlotPool::FreeCount() const {
  return static_cast<size_t>(std::ranges::count(states_, State::kFree));
}

}  // namespace magican::automation::tabless
