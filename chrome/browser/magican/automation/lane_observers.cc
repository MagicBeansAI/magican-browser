// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/lane_observers.h"

#include <cmath>
#include <limits>
#include <utility>

namespace magican::automation {

namespace {

// Geometry is stored as floats, so check the range before narrowing.
std::optional<double> FiniteNumber(const base::DictValue& dict,
                                   std::string_view key) {
  std::optional<double> value = dict.FindDouble(key);
  if (!value || !std::isfinite(*value) ||
      std::abs(*value) > std::numeric_limits<float>::max()) {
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

void LaneObservers::SetStatus(LaneStatus status) {
  const std::string lane = status.lane;
  LaneStatus& stored =
      statuses_.insert_or_assign(lane, std::move(status)).first->second;
  for (LaneStatusObserver& observer : status_observers_) {
    observer.OnLaneStatusChanged(stored);
  }
}

const LaneStatus* LaneObservers::GetStatus(const std::string& lane) const {
  auto it = statuses_.find(lane);
  return it == statuses_.end() ? nullptr : &it->second;
}

void LaneObservers::ClearStatus(const std::string& lane) {
  if (statuses_.erase(lane) == 0) {
    return;
  }
  for (LaneStatusObserver& observer : status_observers_) {
    observer.OnLaneStatusCleared(lane);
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
