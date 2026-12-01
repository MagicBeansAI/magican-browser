// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/overlay/automation_overlay_lane_observer.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/notreached.h"
#include "chrome/browser/magican/automation/lane_registry.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect_f.h"

namespace magican {

namespace {

content::WebContents* GetContents(automation::TabKey tab) {
  tabs::TabInterface* tab_interface = tabs::TabHandle(tab).Get();
  return tab_interface ? tab_interface->GetContents() : nullptr;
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
    automation::LaneRegistry& registry)
    : registry_(registry) {
  registry_->observers().AddStatusObserver(this);
  registry_->observers().AddCommandObserver(this);
}

AutomationOverlayLaneObserver::~AutomationOverlayLaneObserver() {
  registry_->observers().RemoveCommandObserver(this);
  registry_->observers().RemoveStatusObserver(this);
  for (const auto& [tab, contents] : displayed_tabs_) {
    if (auto* controller = FindController(contents.get())) {
      controller->Clear();
    }
  }
}

void AutomationOverlayLaneObserver::SetControlRequestHandler(
    ControlRequestHandler handler,
    bool control_connection_available) {
  control_request_handler_ = std::move(handler);
  control_connection_available_ = control_connection_available;
  for (const auto& [tab, contents] : displayed_tabs_) {
    if (auto* controller = FindController(contents.get())) {
      controller->SetControlRequestHandler(HandlerForTab(tab),
                                           control_connection_available_);
    }
  }
}

void AutomationOverlayLaneObserver::OnLaneStatusChanged(
    const automation::LaneStatus& status) {
  for (automation::TabKey tab : registry_->OwnedTabs(status.lane)) {
    UpdateTab(tab, status);
  }
}

void AutomationOverlayLaneObserver::OnLaneStatusCleared(
    const std::string& lane) {
  for (automation::TabKey tab : registry_->OwnedTabs(lane)) {
    ClearTab(tab);
  }
}

void AutomationOverlayLaneObserver::OnLaneRevoked(const std::string& lane) {
  OnLaneStatusCleared(lane);
}

void AutomationOverlayLaneObserver::OnLaneConnectionsChanged(
    const std::string& lane,
    int live) {
  const automation::LaneStatus* status = registry_->observers().GetStatus(lane);
  if (!status || status->status != automation::LaneRunStatus::kRunning) {
    return;
  }
  for (automation::TabKey tab : registry_->OwnedTabs(lane)) {
    if (live == 0) {
      ClearTab(tab);
    } else if (!displayed_tabs_.contains(tab)) {
      UpdateTab(tab, *status);
    }
  }
}

void AutomationOverlayLaneObserver::OnTabLaneChanged(
    automation::TabKey tab,
    const std::optional<std::string>& lane) {
  ClearTab(tab);
  if (lane) {
    if (const automation::LaneStatus* status =
            registry_->observers().GetStatus(*lane)) {
      UpdateTab(tab, *status);
    }
  }
}

void AutomationOverlayLaneObserver::UpdateTab(
    automation::TabKey tab,
    const automation::LaneStatus& status) {
  if (!registry_->RunIsOpen(status.lane) ||
      (status.status == automation::LaneRunStatus::kRunning &&
       registry_->LiveConnections(status.lane) == 0)) {
    ClearTab(tab);
    return;
  }
  if (content::WebContents* contents = GetContents(tab);
      contents && !status.execution_id.empty()) {
    pending_commands_.erase(tab);
    auto previous = displayed_tabs_.find(tab);
    if (previous != displayed_tabs_.end() &&
        previous->second.get() != contents) {
      ClearTab(tab);
    }
    displayed_tabs_.insert_or_assign(tab, contents->GetWeakPtr());
    auto* controller =
        AutomationOverlayController::GetOrCreateForWebContents(contents);
    controller->Update(status.lane, status.execution_id,
                       ToOverlayState(status));
    controller->SetControlRequestHandler(HandlerForTab(tab),
                                         control_connection_available_);
  }
}

AutomationOverlayController::ControlRequestHandler
AutomationOverlayLaneObserver::HandlerForTab(automation::TabKey tab) const {
  if (control_request_handler_.is_null()) {
    return {};
  }
  return base::BindRepeating(
      [](ControlRequestHandler handler, automation::TabKey tab,
         std::string_view lane, std::string_view execution_id,
         mojom::OverlayControlAction action) {
        return handler.Run(tab, lane, execution_id, action);
      },
      control_request_handler_, tab);
}

void AutomationOverlayLaneObserver::ClearTab(automation::TabKey tab) {
  pending_commands_.erase(tab);
  if (auto displayed = displayed_tabs_.find(tab);
      displayed != displayed_tabs_.end()) {
    if (auto* controller = FindController(displayed->second.get())) {
      controller->Clear();
    }
    displayed_tabs_.erase(displayed);
  }
}

void AutomationOverlayLaneObserver::OnLaneCommandWillDispatch(
    const automation::LaneCommand& command) {
  const auto action = ActionForCommand(command);
  if (!action || !registry_->IsOwned(command.lane, command.tab)) {
    return;
  }
  content::WebContents* contents = GetContents(command.tab);
  if (!contents) {
    return;
  }
  auto displayed = displayed_tabs_.find(command.tab);
  if (displayed == displayed_tabs_.end() ||
      displayed->second.get() != contents) {
    if (const automation::LaneStatus* status =
            registry_->observers().GetStatus(command.lane)) {
      UpdateTab(command.tab, *status);
    }
  }
  if (auto* controller = FindController(contents)) {
    if (auto context = controller->BeginCommand()) {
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
