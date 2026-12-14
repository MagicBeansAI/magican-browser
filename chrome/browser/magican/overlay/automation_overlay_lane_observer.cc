// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/overlay/automation_overlay_lane_observer.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/notreached.h"
#include "base/strings/string_util.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "chrome/browser/magican/automation/lane_registry.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/overlay/automation_overlay_controls.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect_f.h"

namespace magican {

namespace {

constexpr auto kControlActionTimeout = base::Seconds(10);

const automation::LaneStatus* AvailableRunStatus(
    const automation::LaneRegistry& registry,
    const automation::LaneStatus* status,
    wheel::WheelSnapshot snapshot) {
  if (!status || status->execution_id.empty() ||
      (status->status == automation::LaneRunStatus::kRunning &&
       snapshot.driver != wheel::WheelDriver::kYou &&
       registry.LiveConnections(status->lane) == 0)) {
    return nullptr;
  }
  return status;
}

bool AllowsAgentEffects(wheel::WheelSnapshot snapshot) {
  return !snapshot.driver || snapshot.driver == wheel::WheelDriver::kMagican;
}

content::WebContents* GetContents(automation::TabKey tab) {
  tabs::TabInterface* tab_interface = tabs::TabHandle(tab).Get();
  auto* contents = tab_interface ? tab_interface->GetContents() : nullptr;
  return NoAiTab(contents) ? nullptr : contents;
}

AutomationOverlayController* FindController(content::WebContents* contents) {
  return contents ? AutomationOverlayController::FromWebContents(contents)
                  : nullptr;
}

mojom::OverlayState ToOverlayState(const automation::LaneStatus& status) {
  using automation::LaneRunStatus;
  using mojom::OverlayState;
  if (status.escalation && !status.escalation->empty() &&
      (status.status == LaneRunStatus::kPaused ||
       status.status == LaneRunStatus::kWaitingUser)) {
    return status.escalation == "loop_detected" ? OverlayState::kLoopDetected
                                                : OverlayState::kEscalated;
  }
  switch (status.status) {
    case LaneRunStatus::kRunning:
      return OverlayState::kRunning;
    case LaneRunStatus::kWaitingUser:
      return status.input_type == "external_action"
                 ? OverlayState::kPaused
                 : OverlayState::kWaitingForInput;
    case LaneRunStatus::kPaused:
      return OverlayState::kPaused;
    case LaneRunStatus::kWaitingChildren:
      return OverlayState::kWaitingForChildren;
    case LaneRunStatus::kSucceeded:
      return OverlayState::kSucceeded;
    case LaneRunStatus::kFailed:
      return OverlayState::kFailed;
  }
  NOTREACHED();
}

std::optional<mojom::OverlayAction> ActionForCommand(
    const automation::LaneCommand& command) {
  using automation::LanePointerEvent;
  using mojom::OverlayAction;
  if (command.pointer_event) {
    switch (*command.pointer_event) {
      case LanePointerEvent::kMove:
        return OverlayAction::kMove;
      case LanePointerEvent::kDrag:
        return OverlayAction::kDrag;
      case LanePointerEvent::kPress:
      case LanePointerEvent::kRelease:
        return OverlayAction::kClick;
      case LanePointerEvent::kWheel:
        return OverlayAction::kScroll;
    }
    NOTREACHED();
  }
  if (command.method == "Input.dispatchMouseEvent") {
    return OverlayAction::kPointer;
  }
  if (command.method == "Input.insertText") {
    return OverlayAction::kType;
  }
  if (command.method == "Input.dispatchKeyEvent" && !command.key_release) {
    return OverlayAction::kKey;
  }
  if (command.method == "Page.navigate") {
    return OverlayAction::kNavigate;
  }
  if (command.method == "Page.captureScreenshot") {
    return OverlayAction::kScreenshot;
  }
  return std::nullopt;
}

mojom::OverlayRectPtr EffectBounds(const automation::LaneCommand& command) {
  if (command.child_session || command.method != "Input.dispatchMouseEvent") {
    return nullptr;
  }
  if (command.rect) {
    const gfx::RectF& rect = *command.rect;
    return mojom::OverlayRect::New(rect.x(), rect.y(), rect.width(),
                                   rect.height());
  }
  if (command.point) {
    return mojom::OverlayRect::New(command.point->x(), command.point->y(), 0,
                                   0);
  }
  return nullptr;
}

}  // namespace

AutomationOverlayLaneObserver::AutomationOverlayLaneObserver(
    automation::LaneRegistry& registry,
    ControlRequestHandler request_control)
    : registry_(registry), request_control_(std::move(request_control)) {
  registry_->observers().AddStatusObserver(this);
  registry_->observers().AddCommandObserver(this);
}

AutomationOverlayLaneObserver::~AutomationOverlayLaneObserver() {
  registry_->observers().RemoveCommandObserver(this);
  registry_->observers().RemoveStatusObserver(this);
  wheel_observations_.clear();
  while (!displayed_tabs_.empty()) {
    ClearTab(displayed_tabs_.begin()->first);
  }
}

void AutomationOverlayLaneObserver::SetControlConnectionAvailable(
    bool available) {
  if (control_connection_available_ == available) {
    return;
  }
  control_connection_available_ = available;
  for (const auto& [tab, displayed] : displayed_tabs_) {
    if (const auto lane = registry_->LaneOf(tab); lane && displayed.contents) {
      const auto snapshot = wheel::ReadWheelState(tab);
      const auto* status = AvailableRunStatus(
          *registry_, registry_->observers().GetStatus(*lane), snapshot);
      UpdateControls(tab, displayed.contents.get(), status, snapshot);
    }
  }
}

void AutomationOverlayLaneObserver::OnLaneStatusChanged(
    const automation::LaneStatus& status) {
  revoked_statuses_.erase(status.lane);
  pending_controls_.erase(status.lane);
  for (automation::TabKey tab : registry_->OwnedTabs(status.lane)) {
    WatchTabWheel(tab);
    UpdateTab(tab, status.lane, &status, wheel::ReadWheelState(tab));
  }
}

void AutomationOverlayLaneObserver::OnLaneStatusCleared(
    const std::string& lane) {
  revoked_statuses_.erase(lane);
  pending_controls_.erase(lane);
  for (automation::TabKey tab : registry_->OwnedTabs(lane)) {
    UpdateTab(tab, lane, nullptr, wheel::ReadWheelState(tab));
  }
}

void AutomationOverlayLaneObserver::OnLaneRevoked(const std::string& lane) {
  if (registry_->observers().GetStatus(lane)) {
    revoked_statuses_.insert(lane);
  }
  ClearLaneDisplay(lane);
}

void AutomationOverlayLaneObserver::OnLaneConnectionsChanged(
    const std::string& lane,
    int live) {
  const automation::LaneStatus* status = registry_->observers().GetStatus(lane);
  if (!status || status->status != automation::LaneRunStatus::kRunning) {
    return;
  }
  for (automation::TabKey tab : registry_->OwnedTabs(lane)) {
    const auto snapshot = wheel::ReadWheelState(tab);
    if (live == 0 || !displayed_tabs_.contains(tab) || snapshot.driver) {
      UpdateTab(tab, lane, status, snapshot);
    }
  }
}

void AutomationOverlayLaneObserver::OnTabLaneChanged(
    automation::TabKey tab,
    const std::optional<std::string>& lane) {
  ClearTab(tab);
  wheel_observations_.erase(tab);
  if (lane) {
    WatchTabWheel(tab);
    RefreshTab(tab);
  }
}

void AutomationOverlayLaneObserver::WatchTabWheel(automation::TabKey tab) {
  if (!wheel::IsWheelUiEnabled() || wheel_observations_.contains(tab)) {
    return;
  }
  wheel_observations_[tab] = std::make_unique<wheel::WheelStateObservation>(
      tab, base::BindRepeating(&AutomationOverlayLaneObserver::OnWheelChanged,
                               weak_factory_.GetWeakPtr(), tab));
}

void AutomationOverlayLaneObserver::OnWheelChanged(
    automation::TabKey tab,
    wheel::WheelSnapshot snapshot) {
  if (const auto lane = registry_->LaneOf(tab)) {
    UpdateTab(tab, *lane, registry_->observers().GetStatus(*lane), snapshot);
  }
}

void AutomationOverlayLaneObserver::UpdateTab(
    automation::TabKey tab,
    const std::string& lane,
    const automation::LaneStatus* status,
    wheel::WheelSnapshot snapshot) {
  if (!registry_->RunIsOpen(lane) || revoked_statuses_.contains(lane)) {
    ClearTab(tab);
    return;
  }
  status = AvailableRunStatus(*registry_, status, snapshot);
  auto* tab_interface = tabs::TabHandle(tab).Get();
  auto* contents = tab_interface ? tab_interface->GetContents() : nullptr;
  if (!contents || NoAiTab(contents) || (!status && !snapshot.driver)) {
    ClearTab(tab);
    return;
  }
  pending_commands_.erase(tab);
  auto previous = displayed_tabs_.find(tab);
  if (previous != displayed_tabs_.end() &&
      previous->second.contents.get() != contents) {
    ClearTab(tab);
  }
  auto [displayed, inserted] = displayed_tabs_.try_emplace(tab);
  if (inserted) {
    displayed->second.contents = contents->GetWeakPtr();
    displayed->second.will_discard =
        tab_interface->RegisterWillDiscardContents(base::BindRepeating(
            [](base::WeakPtr<AutomationOverlayLaneObserver> observer,
               automation::TabKey tab, tabs::TabInterface*,
               content::WebContents*, content::WebContents*) {
              // TabModel publishes before its new WebContents is installed.
              base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
                  FROM_HERE,
                  base::BindOnce(&AutomationOverlayLaneObserver::RefreshTab,
                                 observer, tab));
            },
            weak_factory_.GetWeakPtr(), tab));
  }
  if (status && AllowsAgentEffects(snapshot)) {
    // The lane identifier is an opaque routing key. Only the admitted peer
    // display name identifies a person; without one, keep the localized
    // Magican cursor tag on its own.
    const std::string cursor_name = status->lane == lane && status->peer
                                        ? *status->peer
                                        : std::string();
    AutomationOverlayController::GetOrCreateForWebContents(contents)->Update(
        ToOverlayState(*status), std::move(cursor_name));
  } else if (auto* controller = FindController(contents)) {
    controller->Clear();
  }
  UpdateControls(tab, contents, status, snapshot);
}

void AutomationOverlayLaneObserver::RefreshTab(automation::TabKey tab) {
  OnWheelChanged(tab, wheel::ReadWheelState(tab));
}

void AutomationOverlayLaneObserver::UpdateControls(
    automation::TabKey tab,
    content::WebContents* contents,
    const automation::LaneStatus* status,
    wheel::WheelSnapshot snapshot) {
  if (request_control_.is_null() && !snapshot.driver) {
    if (auto* controls = AutomationOverlayControls::FromWebContents(contents)) {
      controls->Clear();
    }
    return;
  }
  auto* controls =
      AutomationOverlayControls::GetOrCreateForWebContents(contents);
  AutomationOverlayControls::Request request;
  std::optional<mojom::OverlayState> state;
  bool enabled = false;
  if (status) {
    state = ToOverlayState(*status);
    if (!request_control_.is_null()) {
      enabled = control_connection_available_ &&
                !pending_controls_.contains(status->lane);
      request =
          base::BindRepeating(&AutomationOverlayLaneObserver::RequestControl,
                              weak_factory_.GetWeakPtr(), tab, status->lane,
                              status->execution_id, snapshot);
    }
  }
  controls->Present(state, enabled, std::move(request), snapshot.driver);
}

void AutomationOverlayLaneObserver::RefreshLaneControls(
    const std::string& lane) {
  const auto* status = registry_->observers().GetStatus(lane);
  for (automation::TabKey tab : registry_->OwnedTabs(lane)) {
    auto displayed = displayed_tabs_.find(tab);
    if (displayed != displayed_tabs_.end() && displayed->second.contents) {
      const auto snapshot = wheel::ReadWheelState(tab);
      UpdateControls(tab, displayed->second.contents.get(),
                     AvailableRunStatus(*registry_, status, snapshot),
                     snapshot);
    }
  }
}

void AutomationOverlayLaneObserver::RequestControl(
    automation::TabKey tab,
    const std::string& lane,
    const std::string& execution_id,
    wheel::WheelSnapshot presented_wheel,
    automation::ExecutionControlAction action) {
  if (!control_connection_available_ || pending_controls_.contains(lane) ||
      revoked_statuses_.contains(lane) || !registry_->RunIsOpen(lane) ||
      !registry_->IsOwned(lane, tab) || !GetContents(tab)) {
    return;
  }
  const auto current_wheel = wheel::ReadWheelState(tab);
  const auto* status = AvailableRunStatus(
      *registry_, registry_->observers().GetStatus(lane), current_wheel);
  if (presented_wheel != current_wheel || !status ||
      status->execution_id != execution_id ||
      !AutomationOverlayControls::IsActionAllowed(
          ToOverlayState(*status), action, current_wheel.driver) ||
      !request_control_.Run(tab, lane, execution_id, action)) {
    return;
  }

  auto timer = std::make_unique<base::OneShotTimer>();
  timer->Start(
      FROM_HERE, kControlActionTimeout,
      base::BindOnce(&AutomationOverlayLaneObserver::ClearPendingControl,
                     weak_factory_.GetWeakPtr(), lane));
  pending_controls_.emplace(lane, std::move(timer));
  RefreshLaneControls(lane);
}

void AutomationOverlayLaneObserver::ClearPendingControl(
    const std::string& lane) {
  pending_controls_.erase(lane);
  RefreshLaneControls(lane);
}

void AutomationOverlayLaneObserver::ClearLaneDisplay(const std::string& lane) {
  pending_controls_.erase(lane);
  for (automation::TabKey tab : registry_->OwnedTabs(lane)) {
    ClearTab(tab);
  }
}

void AutomationOverlayLaneObserver::ClearTab(automation::TabKey tab) {
  pending_commands_.erase(tab);
  if (auto displayed = displayed_tabs_.find(tab);
      displayed != displayed_tabs_.end()) {
    if (auto* controller = FindController(displayed->second.contents.get())) {
      controller->Clear();
    }
    if (content::WebContents* contents = displayed->second.contents.get()) {
      if (auto* controls =
              AutomationOverlayControls::FromWebContents(contents)) {
        controls->Clear();
      }
    }
    displayed_tabs_.erase(displayed);
  }
}

void AutomationOverlayLaneObserver::OnLaneCommandWillDispatch(
    const automation::LaneCommand& command) {
  const auto action = ActionForCommand(command);
  const auto snapshot = wheel::ReadWheelState(command.tab);
  if (!action || !registry_->IsOwned(command.lane, command.tab) ||
      !AllowsAgentEffects(snapshot)) {
    return;
  }
  content::WebContents* contents = GetContents(command.tab);
  if (!contents) {
    return;
  }
  auto displayed = displayed_tabs_.find(command.tab);
  if (displayed == displayed_tabs_.end() ||
      displayed->second.contents.get() != contents) {
    UpdateTab(command.tab, command.lane,
              registry_->observers().GetStatus(command.lane), snapshot);
  }
  if (auto* controller = FindController(contents)) {
    if (auto context = controller->BeginCommand(command.tab, snapshot)) {
      controller->ShowEffect(*context, *action,
                             mojom::OverlayEffectPhase::kPreview,
                             EffectBounds(command));
      pending_commands_.insert_or_assign(
          command.tab, PendingCommand{command.command_id, command.generation,
                                      std::move(*context), *action});
    }
  }
}

void AutomationOverlayLaneObserver::OnLaneCommandCompleted(
    const automation::LaneCommand& command,
    const std::optional<std::string>& error) {
  auto pending = pending_commands_.find(command.tab);
  if (pending == pending_commands_.end() ||
      pending->second.id != command.command_id ||
      pending->second.generation != command.generation) {
    return;
  }
  PendingCommand handled = std::move(pending->second);
  pending_commands_.erase(pending);
  if (!registry_->IsOwned(command.lane, command.tab)) {
    return;
  }
  if (!error &&
      command.pointer_event != automation::LanePointerEvent::kRelease) {
    return;
  }
  if (auto* controller = FindController(GetContents(command.tab))) {
    controller->ShowEffect(handled.context, handled.action,
                           error ? mojom::OverlayEffectPhase::kFailed
                                 : mojom::OverlayEffectPhase::kComplete,
                           EffectBounds(command));
  }
}

}  // namespace magican
