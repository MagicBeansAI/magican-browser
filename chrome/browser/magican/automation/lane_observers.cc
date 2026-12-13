// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/lane_observers.h"

#include <cmath>
#include <utility>

#include "base/functional/bind.h"
#include "base/notreached.h"
#include "base/numerics/safe_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"

namespace magican::automation {

namespace {

// A number stored under `key` that a float holds; ints count too. Client
// params can carry anything, and converting a double beyond float's range is
// undefined.
std::optional<double> FiniteNumber(const base::DictValue& dict,
                                   std::string_view key) {
  std::optional<double> value = dict.FindDouble(key);
  if (!value || !std::isfinite(*value) ||
      !base::IsValueInRangeForNumericType<float>(*value)) {
    return std::nullopt;
  }
  return value;
}

std::optional<gfx::RectF> FiniteRect(const base::DictValue* dict) {
  if (!dict) {
    return std::nullopt;
  }
  std::optional<double> x = FiniteNumber(*dict, "x");
  std::optional<double> y = FiniteNumber(*dict, "y");
  std::optional<double> width = FiniteNumber(*dict, "width");
  std::optional<double> height = FiniteNumber(*dict, "height");
  if (!x || !y || !width || !height) {
    return std::nullopt;
  }
  return gfx::RectF(static_cast<float>(*x), static_cast<float>(*y),
                    static_cast<float>(*width), static_cast<float>(*height));
}

}  // namespace

LaneStatus::LaneStatus() = default;
LaneStatus::LaneStatus(const LaneStatus&) = default;
LaneStatus& LaneStatus::operator=(const LaneStatus&) = default;
LaneStatus::LaneStatus(LaneStatus&&) = default;
LaneStatus& LaneStatus::operator=(LaneStatus&&) = default;
LaneStatus::~LaneStatus() = default;

LaneCommand::LaneCommand() = default;
LaneCommand::LaneCommand(const LaneCommand&) = default;
LaneCommand& LaneCommand::operator=(const LaneCommand&) = default;
LaneCommand::LaneCommand(LaneCommand&&) = default;
LaneCommand& LaneCommand::operator=(LaneCommand&&) = default;
LaneCommand::~LaneCommand() = default;

std::string_view ExecutionControlActionName(ExecutionControlAction action) {
  switch (action) {
    case ExecutionControlAction::kStop:
      return "stop";
    case ExecutionControlAction::kCancel:
      return "cancel";
    case ExecutionControlAction::kResume:
      return "resume";
    case ExecutionControlAction::kDone:
      return "done";
    case ExecutionControlAction::kKeepTrying:
      return "keep_trying";
    case ExecutionControlAction::kPause:
      return "pause";
  }
  NOTREACHED();
}

std::optional<ExecutionControlAction> ParseExecutionControlAction(
    std::string_view name) {
  for (ExecutionControlAction action :
       {ExecutionControlAction::kStop, ExecutionControlAction::kCancel,
        ExecutionControlAction::kResume, ExecutionControlAction::kDone,
        ExecutionControlAction::kKeepTrying, ExecutionControlAction::kPause}) {
    if (ExecutionControlActionName(action) == name) {
      return action;
    }
  }
  return std::nullopt;
}

base::DictValue ExecutionControlParams(std::string_view request_id,
                                       std::string_view lane,
                                       std::string_view execution_id,
                                       ExecutionControlAction action,
                                       bool from_wheel) {
  base::DictValue params;
  params.Set("requestId", request_id);
  params.Set("lane", lane);
  params.Set("executionId", execution_id);
  params.Set("action", ExecutionControlActionName(action));
  if (from_wheel && action == ExecutionControlAction::kResume) {
    params.Set("humanWheelHandoff", true);
  }
  return params;
}

std::optional<LaneRunStatus> ParseLaneRunStatus(std::string_view status) {
  if (status == "running") {
    return LaneRunStatus::kRunning;
  }
  if (status == "waiting_user") {
    return LaneRunStatus::kWaitingUser;
  }
  if (status == "paused") {
    return LaneRunStatus::kPaused;
  }
  if (status == "waiting_children") {
    return LaneRunStatus::kWaitingChildren;
  }
  if (status == "succeeded") {
    return LaneRunStatus::kSucceeded;
  }
  if (status == "failed") {
    return LaneRunStatus::kFailed;
  }
  return std::nullopt;
}

void FillCommandDetails(const base::DictValue& params, LaneCommand& command) {
  if (const std::string* type = params.FindString("type")) {
    if (command.method == "Input.dispatchMouseEvent") {
      if (*type == "mouseMoved") {
        command.pointer_event = params.FindInt("buttons").value_or(0) != 0
                                    ? LanePointerEvent::kDrag
                                    : LanePointerEvent::kMove;
      } else if (*type == "mousePressed") {
        command.pointer_event = LanePointerEvent::kPress;
      } else if (*type == "mouseReleased") {
        command.pointer_event = LanePointerEvent::kRelease;
      } else if (*type == "mouseWheel") {
        command.pointer_event = LanePointerEvent::kWheel;
      }
    } else if (command.method == "Input.dispatchKeyEvent") {
      command.key_release = *type == "keyUp";
    }
  }
  std::optional<double> x = FiniteNumber(params, "x");
  std::optional<double> y = FiniteNumber(params, "y");
  if (x && y) {
    command.point = gfx::PointF(static_cast<float>(*x), static_cast<float>(*y));
  }
  command.rect = FiniteRect(params.FindDict("clip"));
  if (!command.rect) {
    command.rect = FiniteRect(params.FindDict("rect"));
  }
  if (command.method == "Page.navigate") {
    if (const std::string* url = params.FindString("url")) {
      command.navigate_url = *url;
    }
  }
}

LaneObservers::LaneObservers() = default;
LaneObservers::~LaneObservers() = default;

void LaneObservers::AddStatusObserver(LaneStatusObserver* observer) {
  status_observers_.AddObserver(observer);
}

void LaneObservers::RemoveStatusObserver(LaneStatusObserver* observer) {
  status_observers_.RemoveObserver(observer);
}

void LaneObservers::AddCommandObserver(LaneCommandObserver* observer) {
  command_observers_.AddObserver(observer);
}

void LaneObservers::RemoveCommandObserver(LaneCommandObserver* observer) {
  command_observers_.RemoveObserver(observer);
}

bool LaneObservers::HasCommandObservers() const {
  return !command_observers_.empty();
}

namespace {
}  // namespace

base::CallbackListSubscription LaneObservers::AddPendingItemObserver(
    base::RepeatingClosure callback) {
  return pending_item_callbacks_.Add(std::move(callback));
}

std::optional<std::string> LaneObservers::ShownPendingItem(
    const LaneStatus* status) {
  return status && (status->status == LaneRunStatus::kWaitingUser ||
                    status->status == LaneRunStatus::kPaused)
             ? status->pending_item_id
             : std::nullopt;
}

void LaneObservers::SetStatus(LaneStatus status) {
  const bool item_changed =
      ShownPendingItem(GetStatus(status.lane)) != ShownPendingItem(&status);
  statuses_.insert_or_assign(status.lane, status);
  if (item_changed) {
    pending_item_callbacks_.Notify();
  }
  // Observers get their own copy: one may set or clear the stored status
  // while the others are told.
  for (LaneStatusObserver& observer : status_observers_) {
    observer.OnLaneStatusChanged(status);
  }
}

const LaneStatus* LaneObservers::GetStatus(const std::string& lane) const {
  auto it = statuses_.find(lane);
  return it == statuses_.end() ? nullptr : &it->second;
}

void LaneObservers::ClearStatus(const std::string& lane) {
  // A copy: `lane` may be the stored status's own field.
  const std::string cleared = lane;
  const bool had_item = ShownPendingItem(GetStatus(cleared)).has_value();
  if (statuses_.erase(cleared) == 0) {
    return;
  }
  if (had_item) {
    pending_item_callbacks_.Notify();
  }
  for (LaneStatusObserver& observer : status_observers_) {
    observer.OnLaneStatusCleared(cleared);
  }
}

void LaneObservers::SetTraceSink(const std::string& lane, LaneTraceSink* sink) {
  if (auto it = trace_sinks_.find(lane); it != trace_sinks_.end()) {
    if (it->second == sink) {
      return;
    }
    EndTrace(lane, /*end_marker=*/false);
  }
  trace_epochs_.insert_or_assign(lane, next_trace_epoch_++);
  trace_sinks_.insert_or_assign(lane, sink);
}

void LaneObservers::RemoveTraceSink(LaneTraceSink* sink) {
  for (auto it = trace_sinks_.begin(); it != trace_sinks_.end();) {
    if (it->second == sink) {
      const std::string lane = it->first;
      deferred_trace_ends_.erase(lane);
      pending_trace_bodies_.erase(lane);
      trace_epochs_.erase(lane);
      it = trace_sinks_.erase(it);
      trace_stopped_.Notify(lane);
    } else {
      ++it;
    }
  }
}

base::CallbackListSubscription LaneObservers::RegisterTraceStoppedCallback(
    base::RepeatingCallback<void(const std::string&)> callback) {
  return trace_stopped_.Add(std::move(callback));
}

bool LaneObservers::IsObserved(const std::string& lane) const {
  return trace_sinks_.contains(lane);
}

uint64_t LaneObservers::CurrentTraceEpoch(const std::string& lane) const {
  auto it = trace_epochs_.find(lane);
  return it == trace_epochs_.end() ? 0 : it->second;
}

void LaneObservers::SendTraceFrame(const std::string& lane,
                                   std::string_view method,
                                   base::DictValue params) {
  if (auto it = trace_sinks_.find(lane); it != trace_sinks_.end()) {
    it->second->SendTraceFrame(method, std::move(params));
  }
}

void LaneObservers::EndTrace(const std::string& lane, bool end_marker) {
  auto it = trace_sinks_.find(lane);
  if (it == trace_sinks_.end()) {
    return;
  }
  const auto body_count = pending_trace_bodies_.find(lane);
  if (end_marker && body_count != pending_trace_bodies_.end() &&
      body_count->second > 0) {
    PendingTraceEnd pending;
    pending.trace_epoch = trace_epochs_[lane];
    pending.timer = std::make_unique<base::OneShotTimer>();
    pending.timer->Start(
        FROM_HERE, base::Milliseconds(600),
        base::BindOnce(&LaneObservers::OnTraceBodyDeadline,
                       weak_factory_.GetWeakPtr(), lane, pending.trace_epoch));
    deferred_trace_ends_.insert_or_assign(lane, std::move(pending));
    return;
  }
  deferred_trace_ends_.erase(lane);
  pending_trace_bodies_.erase(lane);
  // Out of the map first: the sink closes, and a lane is observed at most
  // once.
  LaneTraceSink* sink = it->second;
  const std::string ended = lane;
  trace_sinks_.erase(it);
  trace_epochs_.erase(lane);
  trace_stopped_.Notify(ended);
  sink->EndTrace(ended, end_marker);
}

uint64_t LaneObservers::BeginTraceBody(const std::string& lane) {
  if (trace_sinks_.contains(lane) && !deferred_trace_ends_.contains(lane)) {
    ++pending_trace_bodies_[lane];
    return trace_epochs_[lane];
  }
  return 0;
}

void LaneObservers::CompleteTraceBody(const std::string& lane,
                                      uint64_t trace_epoch) {
  auto current = trace_epochs_.find(lane);
  if (trace_epoch == 0 || current == trace_epochs_.end() ||
      current->second != trace_epoch) {
    return;
  }
  auto it = pending_trace_bodies_.find(lane);
  if (it == pending_trace_bodies_.end()) {
    return;
  }
  if (it->second > 0) {
    --it->second;
  }
  if (it->second == 0) {
    pending_trace_bodies_.erase(it);
    FinishDeferredTraceEnd(lane, trace_epoch);
  }
}

void LaneObservers::SendTraceFrameForEpoch(const std::string& lane,
                                           uint64_t trace_epoch,
                                           std::string_view method,
                                           base::DictValue params) {
  auto current = trace_epochs_.find(lane);
  if (trace_epoch != 0 && current != trace_epochs_.end() &&
      current->second == trace_epoch) {
    SendTraceFrame(lane, method, std::move(params));
  }
}

void LaneObservers::FinishDeferredTraceEnd(const std::string& lane,
                                           uint64_t trace_epoch) {
  auto pending = deferred_trace_ends_.find(lane);
  auto current_epoch = trace_epochs_.find(lane);
  if (pending == deferred_trace_ends_.end() ||
      pending->second.trace_epoch != trace_epoch ||
      current_epoch == trace_epochs_.end() ||
      current_epoch->second != trace_epoch) {
    return;
  }
  if (pending->second.timer) {
    pending->second.timer->Stop();
  }
  pending_trace_bodies_.erase(lane);
  EndTrace(lane, /*end_marker=*/true);
}

void LaneObservers::OnTraceBodyDeadline(const std::string& lane,
                                        uint64_t trace_epoch) {
  FinishDeferredTraceEnd(lane, trace_epoch);
}

void LaneObservers::NotifyLaneRunOpened(const std::string& lane) {
  for (auto& observer : status_observers_) {
    observer.OnLaneRunOpened(lane);
  }
}

void LaneObservers::NotifyLaneRevoked(const std::string& lane) {
  for (auto& observer : status_observers_) {
    observer.OnLaneRevoked(lane);
  }
}

void LaneObservers::NotifyConnectionsChanged(const std::string& lane,
                                             int live) {
  for (LaneStatusObserver& observer : status_observers_) {
    observer.OnLaneConnectionsChanged(lane, live);
  }
}

void LaneObservers::NotifyTabLaneChanged(
    TabKey tab,
    const std::optional<std::string>& lane) {
  for (LaneStatusObserver& observer : status_observers_) {
    observer.OnTabLaneChanged(tab, lane);
  }
}

void LaneObservers::NotifyLaneRunEnded(const std::string& lane) {
  for (auto& observer : status_observers_) {
    observer.OnLaneRunEnded(lane);
  }
}

void LaneObservers::NotifyTabControlChanged(TabKey tab) {
  for (auto& observer : status_observers_) {
    observer.OnTabControlChanged(tab);
  }
}

void LaneObservers::NotifyCommandWillDispatch(const LaneCommand& command) {
  for (LaneCommandObserver& observer : command_observers_) {
    observer.OnLaneCommandWillDispatch(command);
  }
}

void LaneObservers::NotifyCommandCompleted(
    const LaneCommand& command,
    const std::optional<std::string>& error) {
  for (LaneCommandObserver& observer : command_observers_) {
    observer.OnLaneCommandCompleted(command, error);
  }
}

void LaneObservers::NotifyEvent(const std::string& lane,
                                TabKey tab,
                                int generation,
                                const std::optional<std::string>& child_session,
                                std::string_view method,
                                const base::DictValue& params) {
  for (LaneCommandObserver& observer : command_observers_) {
    observer.OnLaneEvent(lane, tab, generation, child_session, method, params);
  }
}

}  // namespace magican::automation
