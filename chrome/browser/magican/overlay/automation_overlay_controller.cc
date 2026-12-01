// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/overlay/automation_overlay_controller.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/time/time.h"
#include "chrome/browser/profiles/profile.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_provider.h"
#include "url/gurl.h"

namespace magican {

namespace {

constexpr char kEffectsEnabledPref[] = "magican.automation_overlay.effects";
constexpr auto kMoveInterval = base::Milliseconds(16);
constexpr auto kTerminalDuration = base::Milliseconds(1200);
constexpr auto kControlActionTimeout = base::Seconds(10);

bool IsTerminal(mojom::OverlayState state) {
  return state == mojom::OverlayState::kSucceeded ||
         state == mojom::OverlayState::kFailed ||
         state == mojom::OverlayState::kCancelled;
}

bool IsActionAllowed(mojom::OverlayState state,
                     mojom::OverlayControlAction action) {
  switch (state) {
    case mojom::OverlayState::kRunning:
      return action == mojom::OverlayControlAction::kStop;
    case mojom::OverlayState::kPaused:
      return action == mojom::OverlayControlAction::kResume ||
             action == mojom::OverlayControlAction::kCancel;
    case mojom::OverlayState::kWaitingForInput:
    case mojom::OverlayState::kWaitingForChildren:
      return action == mojom::OverlayControlAction::kCancel;
    case mojom::OverlayState::kEscalated:
    case mojom::OverlayState::kLoopDetected:
      return action == mojom::OverlayControlAction::kDone ||
             action == mojom::OverlayControlAction::kKeepTrying ||
             action == mojom::OverlayControlAction::kCancel;
    case mojom::OverlayState::kSucceeded:
    case mojom::OverlayState::kFailed:
    case mojom::OverlayState::kCancelled:
      return false;
  }
  NOTREACHED();
}

}  // namespace

// static
void AutomationOverlayController::RegisterProfilePrefs(
    PrefRegistrySimple* registry) {
  registry->RegisterBooleanPref(kEffectsEnabledPref, true);
}

AutomationOverlayController::AutomationOverlayController(
    content::WebContents* contents)
    : content::WebContentsObserver(contents),
      content::WebContentsUserData<AutomationOverlayController>(*contents) {
  pref_registrar_.Init(
      Profile::FromBrowserContext(contents->GetBrowserContext())->GetPrefs());
  pref_registrar_.Add(
      kEffectsEnabledPref,
      base::BindRepeating(&AutomationOverlayController::PublishState,
                          weak_factory_.GetWeakPtr()));
}

AutomationOverlayController::~AutomationOverlayController() = default;

void AutomationOverlayController::Update(std::string_view lane,
                                         std::string_view execution_id,
                                         mojom::OverlayState state) {
  if (!lane_.empty() && lane_ != lane) {
    Clear();
  }
  if (execution_id_ != execution_id) {
    ++revision_;
    move_timer_.Stop();
    pending_move_.reset();
    pending_action_.reset();
    control_action_timer_.Stop();
    lane_ = lane;
    execution_id_ = execution_id;
  }
  pending_action_.reset();
  control_action_timer_.Stop();
  ++revision_;
  state_ = state;
  terminal_timer_.Stop();
  PublishState();
  if (IsTerminal(state)) {
    terminal_timer_.Start(FROM_HERE, kTerminalDuration, this,
                          &AutomationOverlayController::Clear);
  }
}

void AutomationOverlayController::SetControlRequestHandler(
    ControlRequestHandler handler,
    bool control_connection_available) {
  control_request_handler_ = std::move(handler);
  control_connection_available_ = control_connection_available;
  PublishState();
}

void AutomationOverlayController::Clear() {
  ++revision_;
  execution_id_.clear();
  lane_.clear();
  state_.reset();
  pending_action_.reset();
  control_request_handler_.Reset();
  control_connection_available_ = false;
  last_pointer_or_key_was_from_debugger_ = false;
  terminal_timer_.Stop();
  control_action_timer_.Stop();
  DisconnectAgent();
}

void AutomationOverlayController::RequestAction(
    mojom::OverlayControlAction action,
    bool is_trusted,
    uint64_t revision) {
  content::RenderFrameHost* frame = bound_document_.AsRenderFrameHostIfValid();
  if (!is_trusted || !state_ || !frame || !frame->IsActive() ||
      frame != web_contents()->GetPrimaryMainFrame() || pending_action_ ||
      last_pointer_or_key_was_from_debugger_ ||
      !control_connection_available_ || control_request_handler_.is_null() ||
      revision != revision_ || !IsActionAllowed(*state_, action)) {
    PublishState();
    return;
  }
  if (!control_request_handler_.Run(lane_, execution_id_, action)) {
    PublishState();
    return;
  }
  pending_action_ = action;
  control_action_timer_.Start(
      FROM_HERE, kControlActionTimeout, this,
      &AutomationOverlayController::OnControlActionTimeout);
  PublishState();
}

void AutomationOverlayController::OnInputEvent(
    const content::RenderWidgetHost& host,
    const blink::WebInputEvent& event,
    content::RenderWidgetHost::InputEventObserver::InputEventSource) {
  if (&host != observed_widget_ ||
      (!blink::WebInputEvent::IsMouseEventType(event.GetType()) &&
       !blink::WebInputEvent::IsKeyboardEventType(event.GetType()))) {
    return;
  }
  last_pointer_or_key_was_from_debugger_ =
      (event.GetModifiers() & blink::WebInputEvent::kFromDebugger) != 0;
}

void AutomationOverlayController::RenderWidgetHostDestroyed(
    content::RenderWidgetHost* widget_host) {
  if (observed_widget_ == widget_host) {
    observed_widget_ = nullptr;
  }
}

std::optional<AutomationOverlayController::CommandContext>
AutomationOverlayController::BeginCommand() {
  if (state_ != mojom::OverlayState::kRunning || !EffectsEnabled() ||
      !agent_.is_bound()) {
    return std::nullopt;
  }
  content::RenderFrameHost* frame = bound_document_.AsRenderFrameHostIfValid();
  if (!frame || !frame->IsActive() ||
      frame != web_contents()->GetPrimaryMainFrame()) {
    return std::nullopt;
  }
  return CommandContext{bound_document_, revision_, ++command_};
}

void AutomationOverlayController::ShowEffect(const CommandContext& context,
                                             mojom::OverlayAction action,
                                             mojom::OverlayEffectPhase phase,
                                             mojom::OverlayRectPtr rect) {
  if (!IsCurrentCommand(context)) {
    return;
  }
  if (phase == mojom::OverlayEffectPhase::kPreview &&
      (action == mojom::OverlayAction::kPointer ||
       action == mojom::OverlayAction::kMove ||
       action == mojom::OverlayAction::kDrag)) {
    pending_move_ = PendingMove{context, action, std::move(rect)};
    if (!move_timer_.IsRunning()) {
      move_timer_.Start(FROM_HERE, kMoveInterval, this,
                        &AutomationOverlayController::FlushMove);
    }
    return;
  }

  move_timer_.Stop();
  pending_move_.reset();
  agent_->ShowEffect(action, phase, std::move(rect));
}

void AutomationOverlayController::PrimaryPageChanged(content::Page& page) {
  ++revision_;
  DisconnectAgent();
  if (state_ && !IsTerminal(*state_)) {
    PublishState();
  }
}

void AutomationOverlayController::DidFinishLoad(content::RenderFrameHost* frame,
                                                const GURL& validated_url) {
  if (frame->IsInPrimaryMainFrame() && state_ && !IsTerminal(*state_)) {
    PublishState();
  }
}

void AutomationOverlayController::WebContentsDestroyed() {
  Clear();
}

bool AutomationOverlayController::BindAgent() {
  content::RenderFrameHost* frame = web_contents()->GetPrimaryMainFrame();
  if (!frame || !frame->IsActive() || !frame->IsRenderFrameLive() ||
      !frame->GetLastCommittedURL().SchemeIsHTTPOrHTTPS()) {
    return false;
  }
  if (agent_.is_bound() &&
      bound_document_.AsRenderFrameHostIfValid() == frame) {
    return true;
  }

  DisconnectAgent();
  bound_document_ = frame->GetWeakDocumentPtr();
  frame->GetRemoteAssociatedInterfaces()->GetInterface(&agent_);
  host_receiver_.reset();
  agent_->BindHost(host_receiver_.BindNewEndpointAndPassRemote());
  observed_widget_ = frame->GetRenderWidgetHost();
  if (observed_widget_) {
    observed_widget_->AddInputEventObserver(this);
    observed_widget_->AddObserver(this);
  }
  last_pointer_or_key_was_from_debugger_ = false;
  agent_.set_disconnect_handler(
      base::BindOnce(&AutomationOverlayController::DisconnectAgent,
                     weak_factory_.GetWeakPtr()));
  return true;
}

void AutomationOverlayController::DisconnectAgent() {
  move_timer_.Stop();
  pending_move_.reset();
  if (observed_widget_) {
    observed_widget_->RemoveInputEventObserver(this);
    observed_widget_->RemoveObserver(this);
    observed_widget_ = nullptr;
  }
  host_receiver_.reset();

  content::RenderFrameHost* frame = bound_document_.AsRenderFrameHostIfValid();
  if (agent_.is_bound() && agent_.is_connected() && frame &&
      frame->IsActive()) {
    agent_->Clear();
  }
  agent_.reset();
  bound_document_ = {};
}

void AutomationOverlayController::OnControlActionTimeout() {
  pending_action_.reset();
  PublishState();
}

void AutomationOverlayController::PublishState() {
  if (!state_ || !BindAgent()) {
    return;
  }
  const bool controls_enabled = control_connection_available_ &&
                                !control_request_handler_.is_null() &&
                                !IsTerminal(*state_);
  if (controls_enabled && !host_receiver_.is_bound()) {
    agent_->BindHost(host_receiver_.BindNewEndpointAndPassRemote());
  } else if (!controls_enabled && host_receiver_.is_bound()) {
    host_receiver_.reset();
  }
  const bool effects_enabled = EffectsEnabled();
  if (!effects_enabled || *state_ != mojom::OverlayState::kRunning) {
    move_timer_.Stop();
    pending_move_.reset();
  }
  agent_->Update(*state_, effects_enabled, controls_enabled,
                 pending_action_.has_value(), revision_);
}

void AutomationOverlayController::FlushMove() {
  PendingMove move = std::move(*pending_move_);
  pending_move_.reset();
  if (IsCurrentCommand(move.context)) {
    agent_->ShowEffect(move.action, mojom::OverlayEffectPhase::kPreview,
                       std::move(move.rect));
  }
}

bool AutomationOverlayController::EffectsEnabled() const {
  return pref_registrar_.prefs()->GetBoolean(kEffectsEnabledPref);
}

bool AutomationOverlayController::IsCurrentCommand(
    const CommandContext& context) const {
  content::RenderFrameHost* frame = context.document.AsRenderFrameHostIfValid();
  return frame && frame->IsActive() &&
         frame == web_contents()->GetPrimaryMainFrame() &&
         frame == bound_document_.AsRenderFrameHostIfValid() &&
         state_ == mojom::OverlayState::kRunning && EffectsEnabled() &&
         agent_.is_bound() && context.revision == revision_ &&
         context.command == command_;
}

WEB_CONTENTS_USER_DATA_KEY_IMPL(AutomationOverlayController);

}  // namespace magican
