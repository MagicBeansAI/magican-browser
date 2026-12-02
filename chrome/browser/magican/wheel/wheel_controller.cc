// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_controller.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/memory/ref_counted.h"
#include "chrome/browser/magican/automation/lane_registry.h"

namespace magican::wheel {
namespace {

using automation::Control;
using automation::LaneRunStatus;
using automation::TabKey;

}  // namespace

struct WheelController::Entry : base::RefCounted<Entry> {
  bool available = false;
  bool user_hold = false;
  uint64_t run_epoch = 0;
  WheelSnapshot snapshot;
  base::RepeatingCallbackList<void(WheelSnapshot)> changed;

 private:
  friend class base::RefCounted<Entry>;
  ~Entry() = default;
};

WheelController::Run::Run() = default;
WheelController::Run::~Run() = default;

void WheelController::Run::RetireExecution() {
  if (execution_id) {
    retired_executions.insert(std::move(*execution_id));
    execution_id.reset();
  }
  paused = false;
  terminal = false;
}

WheelController::WheelController(automation::LaneRegistry& registry)
    : registry_(registry) {
  registry_->observers().AddStatusObserver(this);
}

WheelController::~WheelController() {
  registry_->observers().RemoveStatusObserver(this);
}

void WheelController::TabAvailable(TabKey tab) {
  GetOrCreateEntry(tab)->available = true;
  RefreshTab(tab);
  NotifyUpdates();
}

void WheelController::TabDocumentChanged(TabKey tab) {
  RefreshTab(tab, /*invalidate_revision=*/true);
  NotifyUpdates();
}

void WheelController::TabClosed(TabKey tab) {
  auto it = tabs_.find(tab);
  if (it == tabs_.end()) {
    return;
  }
  it->second->available = false;
  RefreshTab(tab);
  PruneTab(tab);
  NotifyUpdates();
}

void WheelController::ClearTabs() {
  for (const auto& [tab, entry] : tabs_) {
    entry->available = false;
    RefreshTab(tab);
  }
  std::erase_if(tabs_,
                [](const auto& tab) { return tab.second->changed.empty(); });
  NotifyUpdates();
}

void WheelController::TakeWheelOnUserInput(TabKey tab) {
  auto it = tabs_.find(tab);
  if (it == tabs_.end() ||
      it->second->snapshot.driver != WheelDriver::kMagican) {
    return;
  }
  it->second->user_hold = true;
  RefreshTab(tab);
  NotifyUpdates();
}

std::optional<uint64_t> WheelController::AgentRevision(TabKey tab) const {
  auto it = tabs_.find(tab);
  if (it == tabs_.end() ||
      it->second->snapshot.driver != WheelDriver::kMagican) {
    return std::nullopt;
  }
  return it->second->snapshot.revision;
}

base::CallbackListSubscription WheelController::WatchWheel(
    TabKey tab,
    WheelChanged callback) {
  auto entry = GetOrCreateEntry(tab);
  const WheelSnapshot initial = entry->snapshot;
  // A subscriber added by a notification may already have seen a snapshot
  // newer than ones still in the delivery queue.
  auto subscription = entry->changed.Add(base::BindRepeating(
      [](uint64_t initial_revision, const WheelChanged& callback,
         WheelSnapshot update) {
        if (update.revision > initial_revision) {
          callback.Run(update);
        }
      },
      initial.revision, callback));
  callback.Run(initial);
  return subscription;
}

void WheelController::OnLaneStatusChanged(
    const automation::LaneStatus& status) {
  if (!registry_->RunIsOpen(status.lane)) {
    return;
  }
  Run& run = runs_[status.lane];
  if (run.retired_executions.contains(status.execution_id)) {
    return;
  }
  const bool learning_execution = !run.execution_id;
  if (run.execution_id != status.execution_id) {
    if (!learning_execution) {
      run.RetireExecution();
      run.epoch = ++run_epoch_;
    }
    run.execution_id = status.execution_id;
  } else if (run.terminal) {
    return;
  }
  run.paused = status.status == LaneRunStatus::kPaused;
  run.terminal = status.status == LaneRunStatus::kSucceeded ||
                 status.status == LaneRunStatus::kFailed;
  // The first status binds an identity to the same browser-local run. It
  // fences older reservations, while preserving a hold taken before status.
  RefreshLane(status.lane, /*invalidate_revision=*/learning_execution);
}

void WheelController::OnLaneRevoked(const std::string& lane) {
  OnLaneRunEnded(lane);
}

void WheelController::OnLaneRunOpened(const std::string& lane) {
  Run& run = runs_[lane];
  run.RetireExecution();
  // Regrant opens a new browser run. The daemon may reuse its execution ID.
  run.retired_executions.clear();
  run.epoch = ++run_epoch_;
  RefreshLane(lane);
}

void WheelController::OnLaneRunEnded(const std::string& lane) {
  if (auto it = runs_.find(lane); it != runs_.end()) {
    it->second.RetireExecution();
  }
  RefreshLane(lane);
}

void WheelController::OnTabControlChanged(TabKey tab) {
  RefreshTab(tab, /*invalidate_revision=*/true);
  NotifyUpdates();
}

void WheelController::OnTabLaneChanged(TabKey tab,
                                       const std::optional<std::string>&) {
  RefreshTab(tab);
  NotifyUpdates();
}

scoped_refptr<WheelController::Entry> WheelController::GetOrCreateEntry(
    TabKey tab) {
  auto [it, inserted] = tabs_.try_emplace(tab);
  if (inserted) {
    auto entry = base::MakeRefCounted<Entry>();
    entry->changed.set_removal_callback(base::BindRepeating(
        &WheelController::PruneTab, weak_factory_.GetWeakPtr(), tab));
    it->second = std::move(entry);
  }
  return it->second;
}

void WheelController::PruneTab(TabKey tab) {
  auto it = tabs_.find(tab);
  if (it != tabs_.end() && !it->second->available &&
      it->second->changed.empty()) {
    tabs_.erase(it);
  }
}

void WheelController::RefreshLane(const std::string& lane,
                                  bool invalidate_revision) {
  for (TabKey tab : registry_->OwnedTabs(lane)) {
    RefreshTab(tab, invalidate_revision);
  }
  NotifyUpdates();
}

void WheelController::RefreshTab(TabKey tab, bool invalidate_revision) {
  auto it = tabs_.find(tab);
  if (it == tabs_.end()) {
    return;
  }
  const auto& entry = it->second;
  uint64_t epoch = 0;
  std::optional<WheelDriver> driver;
  if (entry->available) {
    const std::optional<std::string> lane = registry_->LaneOf(tab);
    if (lane && registry_->RunIsOpen(*lane)) {
      auto run = runs_.find(*lane);
      if (run != runs_.end() && !run->second.terminal) {
        epoch = run->second.epoch;
        const bool holds_this_run =
            entry->user_hold && entry->run_epoch == epoch;
        driver = holds_this_run || run->second.paused ||
                         registry_->GetControl(tab) == Control::kUser
                     ? WheelDriver::kYou
                     : WheelDriver::kMagican;
      }
    }
  }

  if (entry->snapshot.driver == driver && entry->run_epoch == epoch &&
      !(driver && invalidate_revision)) {
    return;
  }
  if (entry->run_epoch != epoch) {
    entry->user_hold = false;
  }
  entry->run_epoch = epoch;
  entry->snapshot = {.driver = driver, .revision = ++revision_};
  if (!entry->changed.empty()) {
    updates_.push_back({entry, entry->snapshot});
  }
}

void WheelController::NotifyUpdates() {
  if (notifying_ || updates_.empty()) {
    return;
  }
  notifying_ = true;
  auto weak = weak_factory_.GetWeakPtr();
  while (!updates_.empty()) {
    auto update = std::move(updates_.front());
    updates_.pop_front();
    // Retain the callback list until dispatch unwinds, including if a
    // callback closes the tab, unsubscribes or triggers another update.
    update.entry->changed.Notify(update.snapshot);
    if (!weak) {
      return;
    }
  }
  notifying_ = false;
}

}  // namespace magican::wheel
