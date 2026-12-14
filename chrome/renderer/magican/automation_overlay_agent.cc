// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican/automation_overlay_agent.h"

#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/notreached.h"
#include "base/strings/strcat.h"
#include "base/values.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "chrome/grit/generated_resources.h"
#include "chrome/grit/renderer_resources.h"
#include "content/public/renderer/render_frame.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_registry.h"
#include "third_party/blink/public/platform/web_isolated_world_info.h"
#include "third_party/blink/public/platform/web_security_origin.h"
#include "third_party/blink/public/platform/web_string.h"
#include "third_party/blink/public/web/web_document.h"
#include "third_party/blink/public/web/web_local_frame.h"
#include "third_party/blink/public/web/web_script_source.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/resource/resource_bundle.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican {

namespace {

std::string_view GetStateName(mojom::OverlayState state) {
  switch (state) {
    case mojom::OverlayState::kRunning:
      return "running";
    case mojom::OverlayState::kPaused:
      return "paused";
    case mojom::OverlayState::kWaitingForInput:
      return "waitingForInput";
    case mojom::OverlayState::kWaitingForChildren:
      return "waitingForChildren";
    case mojom::OverlayState::kEscalated:
      return "escalated";
    case mojom::OverlayState::kLoopDetected:
      return "loopDetected";
    case mojom::OverlayState::kSucceeded:
      return "succeeded";
    case mojom::OverlayState::kFailed:
      return "failed";
    case mojom::OverlayState::kCancelled:
      return "cancelled";
  }
  NOTREACHED();
}

std::string_view GetActionName(mojom::OverlayAction action) {
  switch (action) {
    case mojom::OverlayAction::kPointer:
      return "pointer";
    case mojom::OverlayAction::kMove:
      return "move";
    case mojom::OverlayAction::kClick:
      return "click";
    case mojom::OverlayAction::kDrag:
      return "drag";
    case mojom::OverlayAction::kScroll:
      return "scroll";
    case mojom::OverlayAction::kType:
      return "type";
    case mojom::OverlayAction::kKey:
      return "key";
    case mojom::OverlayAction::kNavigate:
      return "navigate";
    case mojom::OverlayAction::kScreenshot:
      return "screenshot";
  }
  NOTREACHED();
}

// The overlay's status text, localized. Keys match the state and action
// names above and the script's `strings` (automation_overlay.js). The live
// states share their text with the native run controls
// (automation_overlay_controls.cc), so both speak with one voice.
std::string OverlayStringsJson() {
  base::DictValue states;
  for (const auto [state, id] : {
           std::pair{mojom::OverlayState::kRunning,
                     IDS_MAGICAN_AUTOMATION_RUNNING},
           std::pair{mojom::OverlayState::kPaused,
                     IDS_MAGICAN_AUTOMATION_PAUSED},
           std::pair{mojom::OverlayState::kWaitingForInput,
                     IDS_MAGICAN_AUTOMATION_WAITING_FOR_INPUT},
           std::pair{mojom::OverlayState::kWaitingForChildren,
                     IDS_MAGICAN_AUTOMATION_WAITING_FOR_CHILDREN},
           std::pair{mojom::OverlayState::kEscalated,
                     IDS_MAGICAN_AUTOMATION_ESCALATED},
           std::pair{mojom::OverlayState::kLoopDetected,
                     IDS_MAGICAN_AUTOMATION_LOOP_DETECTED},
           std::pair{mojom::OverlayState::kSucceeded,
                     IDS_MAGICAN_OVERLAY_SUCCEEDED},
           std::pair{mojom::OverlayState::kFailed, IDS_MAGICAN_OVERLAY_FAILED},
           std::pair{mojom::OverlayState::kCancelled,
                     IDS_MAGICAN_OVERLAY_CANCELLED},
       }) {
    states.Set(GetStateName(state), l10n_util::GetStringUTF8(id));
  }
  base::DictValue actions;
  for (const auto [action, id] : {
           std::pair{mojom::OverlayAction::kPointer,
                     IDS_MAGICAN_OVERLAY_ACTION_POINTER},
           std::pair{mojom::OverlayAction::kMove,
                     IDS_MAGICAN_OVERLAY_ACTION_MOVE},
           std::pair{mojom::OverlayAction::kClick,
                     IDS_MAGICAN_OVERLAY_ACTION_CLICK},
           std::pair{mojom::OverlayAction::kDrag,
                     IDS_MAGICAN_OVERLAY_ACTION_DRAG},
           std::pair{mojom::OverlayAction::kScroll,
                     IDS_MAGICAN_OVERLAY_ACTION_SCROLL},
           std::pair{mojom::OverlayAction::kType,
                     IDS_MAGICAN_OVERLAY_ACTION_TYPE},
           std::pair{mojom::OverlayAction::kKey,
                     IDS_MAGICAN_OVERLAY_ACTION_KEY},
           std::pair{mojom::OverlayAction::kNavigate,
                     IDS_MAGICAN_OVERLAY_ACTION_NAVIGATE},
           std::pair{mojom::OverlayAction::kScreenshot,
                     IDS_MAGICAN_OVERLAY_ACTION_SCREENSHOT},
       }) {
    actions.Set(GetActionName(action), l10n_util::GetStringUTF8(id));
  }
  base::DictValue strings;
  strings.Set("states", std::move(states));
  strings.Set("actions", std::move(actions));
  strings.Set("stepFailed",
              l10n_util::GetStringUTF8(IDS_MAGICAN_OVERLAY_STEP_FAILED));
  strings.Set("cursorTag",
              l10n_util::GetStringUTF8(IDS_MAGICAN_OVERLAY_CURSOR_TAG));
  return base::WriteJson(strings).value_or("{}");
}

std::string_view GetPhaseName(mojom::OverlayEffectPhase phase) {
  switch (phase) {
    case mojom::OverlayEffectPhase::kPreview:
      return "preview";
    case mojom::OverlayEffectPhase::kComplete:
      return "complete";
    case mojom::OverlayEffectPhase::kFailed:
      return "failed";
  }
  NOTREACHED();
}

}  // namespace

// static
void AutomationOverlayAgent::MaybeCreate(
    content::RenderFrame* frame,
    blink::AssociatedInterfaceRegistry* registry) {
  if (frame->IsMainFrame()) {
    // The agent deletes itself when its frame is destroyed.
    new AutomationOverlayAgent(frame, registry);
  }
}

AutomationOverlayAgent::AutomationOverlayAgent(
    content::RenderFrame* frame,
    blink::AssociatedInterfaceRegistry* registry)
    : content::RenderFrameObserver(frame) {
  registry->AddInterface<mojom::AutomationOverlayAgent>(base::BindRepeating(
      &AutomationOverlayAgent::Bind, weak_factory_.GetWeakPtr()));
}

AutomationOverlayAgent::~AutomationOverlayAgent() = default;

void AutomationOverlayAgent::Bind(
    mojo::PendingAssociatedReceiver<mojom::AutomationOverlayAgent> receiver) {
  Clear();
  receiver_.reset();
  receiver_.Bind(std::move(receiver));
  receiver_.set_disconnect_handler(base::BindOnce(
      &AutomationOverlayAgent::OnDisconnect, weak_factory_.GetWeakPtr()));
}

void AutomationOverlayAgent::OnDisconnect() {
  Clear();
  receiver_.reset();
}

void AutomationOverlayAgent::OnDestruct() {
  delete this;
}

void AutomationOverlayAgent::DidCreateNewDocument() {
  receiver_.reset();
  script_installed_ = false;
}

void AutomationOverlayAgent::WillReleaseScriptContext(
    v8::Local<v8::Context> context,
    int world_id) {
  if (world_id == ISOLATED_WORLD_ID_MAGICAN_OVERLAY) {
    script_installed_ = false;
  }
}

bool AutomationOverlayAgent::EnsureScript() {
  if (script_installed_) {
    return true;
  }
  if (render_frame()->GetWebFrame()->GetDocument().IsNull()) {
    return false;
  }
  const std::string script =
      ui::ResourceBundle::GetSharedInstance().LoadDataResourceString(
          IDR_MAGICAN_AUTOMATION_OVERLAY_JS);
  if (script.empty()) {
    return false;
  }

  blink::WebIsolatedWorldInfo info;
  info.human_readable_name = kMagicanOverlayWorldName;
  info.stable_id = kMagicanOverlayWorldName;
  info.security_origin = blink::WebSecurityOrigin(
      url::Origin::Create(GURL(kMagicanOverlayWorldOrigin)));
  blink::SetIsolatedWorldInfo(ISOLATED_WORLD_ID_MAGICAN_OVERLAY, info);
  script_installed_ = true;
  RunScript(script);
  RunScript(base::StrCat({"globalThis.magicanAutomationOverlay.setStrings(",
                          OverlayStringsJson(), ");"}));
  return true;
}

void AutomationOverlayAgent::RunScript(std::string_view script) {
  render_frame()->GetWebFrame()->ExecuteScriptInIsolatedWorld(
      ISOLATED_WORLD_ID_MAGICAN_OVERLAY,
      blink::WebScriptSource(blink::WebString::FromUtf8(script)),
      blink::BackForwardCacheAware::kAllow);
}

void AutomationOverlayAgent::SetCursorName(const std::string& name) {
  if (!EnsureScript()) {
    return;
  }
  const std::string json =
      base::WriteJson(base::Value(name)).value_or("\"\"");
  RunScript(base::StrCat(
      {"globalThis.magicanAutomationOverlay.setCursorName(", json, ");"}));
}

void AutomationOverlayAgent::Update(mojom::OverlayState state,
                                    bool effects_enabled) {
  if (EnsureScript()) {
    RunScript(base::StrCat({"globalThis.magicanAutomationOverlay.update('",
                            GetStateName(state), "', ",
                            effects_enabled ? "true" : "false", ");"}));
  }
}

void AutomationOverlayAgent::ShowEffect(mojom::OverlayAction action,
                                        mojom::OverlayEffectPhase phase,
                                        mojom::OverlayRectPtr rect) {
  if (!script_installed_) {
    return;
  }
  base::DictValue effect;
  effect.Set("action", GetActionName(action));
  effect.Set("phase", GetPhaseName(phase));
  if (rect && std::isfinite(rect->x) && std::isfinite(rect->y) &&
      std::isfinite(rect->width) && std::isfinite(rect->height) &&
      rect->width >= 0 && rect->height >= 0) {
    base::DictValue bounds;
    bounds.Set("x", rect->x);
    bounds.Set("y", rect->y);
    bounds.Set("width", rect->width);
    bounds.Set("height", rect->height);
    effect.Set("rect", std::move(bounds));
  }
  if (std::optional<std::string> json = base::WriteJson(effect)) {
    RunScript(base::StrCat(
        {"globalThis.magicanAutomationOverlay.effect(", *json, ");"}));
  }
}

void AutomationOverlayAgent::Clear() {
  if (script_installed_) {
    RunScript("globalThis.magicanAutomationOverlay.clear();");
  }
}

}  // namespace magican
