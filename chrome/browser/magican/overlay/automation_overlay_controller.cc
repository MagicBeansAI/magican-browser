// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/overlay/automation_overlay_controller.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/no_destructor.h"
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

auto& PageMarkObservers() {
  static base::NoDestructor<
      base::RepeatingCallbackList<void(content::WebContents*,
                                       const AutomationPageMark*)>>
      observers;
  return *observers;
}

void PublishPageMark(content::WebContents* contents,
                     mojom::OverlayAction action,
                     mojom::OverlayEffectPhase phase,
                     const mojom::OverlayRect* rect) {
  const AutomationPageMark mark{action, phase, rect};
  PageMarkObservers().Notify(contents, &mark);
}

auto& PeerPagePointerObservers() {
  static base::NoDestructor<base::RepeatingCallbackList<
      void(content::WebContents*, const PeerPagePointer&)>> observers;
  return *observers;
}

bool IsTerminal(mojom::OverlayState state) {
  return state == mojom::OverlayState::kSucceeded ||
         state == mojom::OverlayState::kFailed ||
         state == mojom::OverlayState::kCancelled;
}

}  // namespace

base::CallbackListSubscription ObserveAutomationPageMarks(
    AutomationPageMarkObserver observer) {
  return PageMarkObservers().Add(std::move(observer));
}

base::CallbackListSubscription ObservePeerPagePointers(
    PeerPagePointerObserver observer) {
  return PeerPagePointerObservers().Add(std::move(observer));
}

void PublishPeerPagePointer(content::WebContents* contents,
                            const PeerPagePointer& pointer) {
  PeerPagePointerObservers().Notify(contents, pointer);
}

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

void AutomationOverlayController::Update(mojom::OverlayState state,
                                         std::string cursor_name) {
  ++revision_;
  state_ = state;
  cursor_name_ = std::move(cursor_name);
  terminal_timer_.Stop();
  PublishState();
  if (IsTerminal(state)) {
    terminal_timer_.Start(FROM_HERE, kTerminalDuration, this,
                          &AutomationOverlayController::Clear);
  }
}

void AutomationOverlayController::Clear() {
  ++revision_;
  state_.reset();
  cursor_name_.clear();
  terminal_timer_.Stop();
  DisconnectAgent();
}

std::optional<AutomationOverlayController::CommandContext>
AutomationOverlayController::BeginCommand(automation::TabKey tab,
                                          wheel::WheelSnapshot snapshot) {
  if (state_ != mojom::OverlayState::kRunning || !EffectsEnabled() ||
      !agent_.is_bound()) {
    return std::nullopt;
  }
  content::RenderFrameHost* frame = bound_document_.AsRenderFrameHostIfValid();
  if (!frame || !frame->IsActive() ||
      frame != web_contents()->GetPrimaryMainFrame()) {
    return std::nullopt;
  }
  return CommandContext{bound_document_, revision_, ++command_, tab, snapshot};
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
  PublishPageMark(web_contents(), action, phase, rect.get());
  // Retain the renderer status text without publishing target coordinates.
  agent_->ShowEffect(action, phase, nullptr);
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
  agent_.set_disconnect_handler(
      base::BindOnce(&AutomationOverlayController::DisconnectAgent,
                     weak_factory_.GetWeakPtr()));
  return true;
}

void AutomationOverlayController::DisconnectAgent() {
  move_timer_.Stop();
  pending_move_.reset();
  PageMarkObservers().Notify(web_contents(), nullptr);
  content::RenderFrameHost* frame = bound_document_.AsRenderFrameHostIfValid();
  if (agent_.is_bound() && agent_.is_connected() && frame &&
      frame->IsActive()) {
    agent_->Clear();
  }
  agent_.reset();
  bound_document_ = {};
}

void AutomationOverlayController::PublishState() {
  if (!state_ || !BindAgent()) {
    return;
  }
  const bool effects_enabled = EffectsEnabled();
  if (!effects_enabled || *state_ != mojom::OverlayState::kRunning) {
    move_timer_.Stop();
    pending_move_.reset();
    PageMarkObservers().Notify(web_contents(), nullptr);
  }
  agent_->SetCursorName(cursor_name_);
  agent_->Update(*state_, effects_enabled);
}

void AutomationOverlayController::FlushMove() {
  PendingMove move = std::move(*pending_move_);
  pending_move_.reset();
  if (IsCurrentCommand(move.context)) {
    PublishPageMark(web_contents(), move.action,
                    mojom::OverlayEffectPhase::kPreview, move.rect.get());
    agent_->ShowEffect(move.action, mojom::OverlayEffectPhase::kPreview,
                       nullptr);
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
         context.command == command_ &&
         context.wheel_snapshot == wheel::ReadWheelState(context.tab);
}

WEB_CONTENTS_USER_DATA_KEY_IMPL(AutomationOverlayController);

}  // namespace magican
