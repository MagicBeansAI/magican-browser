// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican_composer_bindings.h"

#include <array>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_thread_binding.mojom.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/renderer/render_frame.h"
#include "content/public/renderer/v8_value_converter.h"
#include "gin/arguments.h"
#include "gin/converter.h"
#include "gin/function_template.h"
#include "mojo/public/cpp/bindings/callback_helpers.h"
#include "third_party/blink/public/platform/browser_interface_broker_proxy.h"
#include "third_party/blink/public/platform/scheduler/web_agent_group_scheduler.h"
#include "third_party/blink/public/web/web_document.h"
#include "third_party/blink/public/web/web_local_frame.h"
#include "url/gurl.h"
#include "v8/include/v8-microtask-queue.h"
#include "v8/include/v8.h"

namespace magican {
namespace {

constexpr char kInstall[] = R"js(
  (invoke, panel, verifiedStudio, linux) => {
    const root = window.magican ?? {};
    if (window.magican == null) {
      Object.defineProperty(window, 'magican', { value: root });
    }
    if (typeof root !== 'object' || root.composer) return false;
    Object.defineProperty(root, 'composer', { value: Object.freeze({
      panel,
      connect(listener) {
        if (typeof listener === 'function') invoke('connect', listener);
      },
      getState() {
        return new Promise(resolve => invoke('getState', resolve));
      },
      readRecovery() {
        return new Promise(resolve => invoke('readRecovery', resolve));
      },
      queueStartupDev(tabRevision, principal, workspace, projectId, text) {
        return new Promise(resolve =>
          invoke('queueStartupDev', tabRevision, principal, workspace, projectId, text, resolve));
      },
      retryRecovery(ticket) {
        return new Promise(resolve => invoke('retryRecovery', ticket, resolve));
      },
      claimCapturedAsk(id) {
        return new Promise(resolve => invoke('claimCapturedAsk', id, resolve));
      },
      readCapturedAsk(id) {
        return new Promise(resolve => invoke('readCapturedAsk', id, resolve));
      },
      reportCapturedAsk(id, sessionId, live) {
        invoke('reportCapturedAsk', id, sessionId, !!live);
      },
      captureThreadTab(follow) {
        return new Promise(resolve => invoke('captureThreadTab', !!follow, resolve));
      },
      readThreadTab(id, forSend) {
        return new Promise(resolve => invoke('readThreadTab', id, !!forSend, resolve));
      },
      setThreadTabFollow(id, follow) {
        return new Promise(resolve => invoke('setThreadTabFollow', id, !!follow, resolve));
      },
      releaseThreadTab(id) { invoke('releaseThreadTab', id); },
      finishLoomConversation(requestId, accepted) {
        if (!panel) invoke('finishFeedConversation', requestId, accepted);
      },
      finishFeedConversation(requestId, accepted) {
        if (!panel) invoke('finishFeedConversation', requestId, accepted);
      },
      prepareFloorLinkDraft(requestId) {
        if (panel || typeof requestId !== 'string' || requestId.length !== 32) return Promise.resolve(false);
        return new Promise(resolve => invoke('prepareFloorLinkDraft', requestId, resolve));
      },
      finishFloorLinkDraft(requestId, ready) {
        if (panel || typeof requestId !== 'string' || requestId.length !== 32) return Promise.resolve(false);
        return new Promise(resolve => invoke('finishFloorLinkDraft', requestId, !!ready, resolve));
      },
      commitFloorLinkDraft(requestId) {
        if (panel || typeof requestId !== 'string' || requestId.length !== 32) return Promise.resolve(false);
        return new Promise((resolve, reject) => {
          invoke('commitFloorLinkDraft', requestId, accepted => {
            if (typeof accepted === 'boolean') {
              resolve(accepted);
            } else {
              reject(new Error('The link draft commit reply was lost.'));
            }
          });
        });
      },
      validateAskAcrossGroup(requestId, groupToken) {
        if (panel || typeof requestId !== 'string' || requestId.length !== 32 ||
            typeof groupToken !== 'string' || groupToken.length !== 32) return Promise.resolve(false);
        return new Promise(resolve => invoke('validateAskAcrossGroup', requestId, groupToken, resolve));
      },
      prepareStudioDraft(requestId) {
        if (panel || typeof requestId !== 'string' || requestId.length !== 32) return Promise.resolve(false);
        return new Promise(resolve => invoke('prepareStudioDraft', requestId, resolve));
      },
      finishStudioDraft(requestId, delivered) {
        if (panel || typeof requestId !== 'string' || requestId.length !== 32) return Promise.resolve(false);
        return new Promise(resolve => invoke('finishStudioDraft', requestId, !!delivered, resolve));
      },
      suggest(text) {
        if (typeof text !== 'string') return Promise.resolve([]);
        return new Promise(resolve => invoke('suggest', text, resolve))
            .then(result => result.matches);
      },
      editGo(text, start, end, composing, keyword) {
        return new Promise(resolve =>
          invoke('editGo', text, start, end, composing, keyword, resolve))
            .then(result => result.matches);
      },
      editGoWithClassification(text, start, end, composing, keyword) {
        return new Promise(resolve =>
          invoke('editGo', text, start, end, composing, keyword, resolve));
      },
      acceptGoMatch(token) {
        return new Promise(resolve => invoke('acceptGoMatch', token, resolve));
      },
      endGoEdit() { invoke('endGoEdit'); },
      submitGo(text, keyword) { invoke('submitGo', text, keyword); },
      submitGoSplit(text) {
        return new Promise(resolve => invoke('submitGoSplit', text, resolve));
      },
      navigate(text) { invoke('navigate', text); },
      newTab() { invoke('newTab'); },
      back() { invoke('back'); },
      forward() { invoke('forward'); },
      reload() { invoke('reload'); },
      stop() { invoke('stop'); },
      focusPage() { invoke('focusPage'); },
      focusDock() { invoke('focusDock'); },
      showPageInfo() { invoke('showPageInfo'); },
      activateSuggestion(url) { invoke('activateSuggestion', url); },
      setMode(mode, motion, tabRevision = '') {
        invoke('setMode', mode, motion, tabRevision);
      },
      finishRunBarRequest(requestId, opened) {
        if (!panel && typeof opened === 'boolean') {
          invoke('finishRunBarRequest', requestId, opened);
        }
      },
      setDockAtTop(top) { invoke('setDockAtTop', top); },
      reportGoAnchors(presentation, anchors) {
        if (!Array.isArray(anchors) || anchors.length > 96) return;
        invoke('reportGoAnchors', presentation,
               anchors.flatMap(a => [a.id, a.x, a.y, a.width, a.height]));
      },
      activateGoControl(presentation, id, trigger) {
        invoke('activateGoControl', presentation, id, trigger);
      },
      readPageContext() {
        return new Promise(resolve => invoke('readPageContext', resolve));
      },
      readPageTextOptIn() {
        return new Promise(resolve => invoke('readPageTextOptIn', resolve));
      },
      setPageTextOptIn(enabled) {
        return new Promise(resolve => invoke('setPageTextOptIn', !!enabled, resolve));
      },
      readPageText(tabRevision, engineOrigin) {
        return new Promise(resolve => invoke('readPageText', String(tabRevision), String(engineOrigin), resolve));
      },
      confirmPageTextRoute(permit, engineOrigin) {
        return new Promise(resolve => invoke('confirmPageTextRoute', String(permit), String(engineOrigin), resolve));
      },
      ...(!panel ? {
        readTapeExecution(tabRevision) {
          return new Promise(resolve =>
            invoke('readTapeExecution', String(tabRevision), resolve));
        },
        ...(linux ? {
          branchTapeFromWindow(tabRevision, executionId, observationId, bodyJson) {
            return new Promise(resolve =>
              invoke('branchTapeFromWindow', String(tabRevision), String(executionId),
                     String(observationId), String(bodyJson), resolve));
          },
          readLinuxWorkspaceTapePage(tabRevision, executionId, beforeCursorJson) {
            return new Promise(resolve =>
              invoke('readLinuxWorkspaceTapePage', String(tabRevision),
                     String(executionId), String(beforeCursorJson), resolve));
          },
          readLinuxWorkspaceTapeFrame(tabRevision, executionId, observationId, frameExecutionId) {
            return new Promise(resolve =>
              invoke('readLinuxWorkspaceTapeFrame', String(tabRevision), String(executionId),
                     String(observationId), String(frameExecutionId), resolve));
          },
          actLinuxWorkspaceTapeEnding(tabRevision, executionId, action, bodyJson) {
            return new Promise(resolve =>
              invoke('actLinuxWorkspaceTapeEnding', String(tabRevision), String(executionId),
                     String(action), String(bodyJson), resolve));
          },
          readLinuxWorkspaceTape(tabRevision) {
            return new Promise(resolve =>
              invoke('readLinuxWorkspaceTape', String(tabRevision), resolve));
          },
        } : {}),
        reportDisplayedRun(tabRevision, runId) {
          if (typeof tabRevision === 'string' && tabRevision.length <= 64 &&
              typeof runId === 'string' && runId.length <= 128) {
            invoke('reportDisplayedRun', tabRevision, runId);
          }
        },
        setTutorPageCoach(tabRevision, step) {
          if (typeof tabRevision !== 'string' || tabRevision.length > 64) return;
          const cue = step === null ? '' : JSON.stringify(step);
          if (typeof cue === 'string' && cue.length <= 8192) {
            invoke('setTutorPageCoach', tabRevision, cue);
          }
        },
        readTutorPageDigest(tabRevision) {
          return new Promise(resolve =>
            invoke('readTutorPageDigest', String(tabRevision), resolve));
        },
        revealTutorControl(tabRevision, stageId, stepId) {
          if (![tabRevision, stageId, stepId].every(value =>
              typeof value === 'string' && value.length > 0 && value.length <= 256)) {
            return Promise.resolve(false);
          }
          return new Promise(resolve =>
            invoke('revealTutorControl', tabRevision, stageId, stepId, resolve));
        },
        mintOriginalLessonGrant(approval) {
          const request = JSON.stringify(approval);
          if (typeof request !== 'string' || request.length > 4096) {
            return Promise.resolve('');
          }
          return new Promise(resolve =>
            invoke('mintOriginalLessonGrant', request, resolve));
        },
        reportDropMicMounted(tabRevision, mounted) {
          invoke('reportDropMicMounted', String(tabRevision), !!mounted);
        },
        toggleDropMic(tabRevision) {
          return new Promise(resolve =>
            invoke('toggleDropMic', String(tabRevision), resolve));
        },
      } : {}),
      armSelection(tabRevision) {
        return new Promise(resolve => invoke('armSelection', String(tabRevision), resolve));
      },
      captureTabView(tabRevision) {
        return new Promise(resolve => invoke('captureTabView', String(tabRevision), resolve));
      },
      searchWeb(text) {
        return new Promise(resolve => invoke('searchWeb', text, resolve));
      },
      openDrawOverlay() {
        return new Promise(resolve => invoke('openDrawOverlay', resolve));
      },
      ...(verifiedStudio ? {
        openDevStudio(project, task) {
          return new Promise(resolve =>
            invoke('openDevStudio', project, task ?? '', resolve));
        },
        openDevStudioPreview(project, task) {
          return new Promise(resolve =>
            invoke('openDevStudioPreview', project, task ?? '', resolve));
        },
        openDevStudioDiff(project, task, requestId) {
          return new Promise(resolve =>
            invoke('openDevStudioDiff', project, task ?? '', requestId ?? '', resolve));
        },
        openDevStudioTerminal(project, task, thread, session) {
          if (typeof session !== 'string' || session.length === 0) {
            return Promise.resolve(false);
          }
          return new Promise(resolve =>
            invoke('openDevStudioTerminal', project, task ?? '', thread,
                   session, resolve));
        },
      } : {}),
      setGoKeyword(keyword) { invoke('setGoKeyword', keyword); },
      dragGoSite(presentation) { invoke('dragGoSite', presentation); },
      reportExpanded(expanded) {
        if (panel && typeof expanded === 'boolean') {
          invoke('reportExpanded', expanded);
        }
      },
      reportHeight(height, above, quickChatOpen = false) {
        if (!Number.isFinite(height) || height <= 0 || height >= 32768) return;
        if (panel && Number.isFinite(above) && above >= 0 &&
            Math.ceil(above) < Math.ceil(height)) {
          invoke('reportPanelEnvelope', Math.ceil(height), Math.ceil(above),
                 quickChatOpen === true);
        } else {
          invoke('reportHeight', Math.ceil(height));
        }
      },
      getPanelRoom() {
        return panel ? new Promise(resolve => invoke('getPanelRoom', resolve)) :
            Promise.resolve(null);
      },
      adjustPanelPosition(reset) {
        if (panel && typeof reset === 'boolean') invoke('adjustPanelPosition', reset);
      },
      reportPanelVoice(dictate, active, speaking, mode = 'do', rememberOrb = false) {
        if (panel) invoke('reportPanelVoice', dictate, active, speaking, mode, rememberOrb);
      },
      reportDockWidth(width) {
        if (Number.isFinite(width) && width > 0 && width < 32768) {
          invoke('reportDockWidth', Math.ceil(width));
        }
      },
      reportStudioModeAnchor(tabRevision, rect) {
        invoke('reportStudioModeAnchor', tabRevision,
               rect ? [rect.x, rect.y, rect.width, rect.height] : []);
      },
      reportAddressAnchor(rect) {
        invoke('reportAddressAnchor', rect ? [rect.x, rect.y, rect.width, rect.height] : []);
      },
      reportDockRegions(regions) {
        // Matches kMaxComposerFloorDockRegions in composer.mojom.
        if (!Array.isArray(regions) || regions.length > 3) return;
        invoke('reportDockRegions', regions.flatMap(r => [r.x, r.y, r.width, r.height]));
      },
    }) });
    window.dispatchEvent(new Event('magican-composer-ready'));
    return true;
  }
)js";

base::Value PanelRoomValue(const mojom::ComposerPanelRoom& room) {
  base::DictValue result;
  result.Set("above", static_cast<int>(room.above));
  result.Set("below", static_cast<int>(room.below));
  result.Set("opensAbove", room.opens_above);
  return base::Value(std::move(result));
}

std::string_view SecurityName(mojom::ComposerSecurity security) {
  switch (security) {
    case mojom::ComposerSecurity::kSecure:
      return "secure";
    case mojom::ComposerSecurity::kWarning:
      return "warning";
    case mojom::ComposerSecurity::kDangerous:
      return "dangerous";
    case mojom::ComposerSecurity::kNeutral:
      return "neutral";
  }
}

std::string_view FocusName(mojom::ComposerFocusReason reason) {
  switch (reason) {
    case mojom::ComposerFocusReason::kAddress:
      return "address";
    case mojom::ComposerFocusReason::kCommand:
      return "command";
    case mojom::ComposerFocusReason::kSummon:
      return "summon";
    case mojom::ComposerFocusReason::kDismiss:
      return "dismiss";
    case mojom::ComposerFocusReason::kBlur:
      return "blur";
    case mojom::ComposerFocusReason::kDictateStart:
      return "dictate-start";
    case mojom::ComposerFocusReason::kDictateStop:
      return "dictate-stop";
    case mojom::ComposerFocusReason::kToggleVoice:
      return "toggle-voice";
    case mojom::ComposerFocusReason::kTogglePanelMic:
      return "toggle-panel-mic";
    case mojom::ComposerFocusReason::kPanelHidden:
      return "panel-hidden";
    case mojom::ComposerFocusReason::kFoldQuickChat:
      return "fold-quick-chat";
    case mojom::ComposerFocusReason::kLivePttPress:
      return "live-ptt-press";
    case mojom::ComposerFocusReason::kLivePttRelease:
      return "live-ptt-release";
    case mojom::ComposerFocusReason::kLivePttCancel:
      return "live-ptt-cancel";
  }
}

std::string_view ModeName(mojom::ComposerMode mode) {
  using Mode = mojom::ComposerMode;
  switch (mode) {
    case Mode::kGo:
      return "go";
    case Mode::kDo:
      return "do";
    case Mode::kTeach:
      return "teach";
    case Mode::kDev:
      return "dev";
    case Mode::kCommand:
      return "command";
    case Mode::kAnswer:
      return "answer";
  }
}

base::Value TabState(mojom::ComposerTabStatePtr state) {
  if (!state) {
    return base::Value();
  }
  base::DictValue value;
  value.Set("url", state->url);
  value.Set("title", state->title);
  value.Set("security", SecurityName(state->security));
  value.Set("canGoBack", state->can_go_back);
  value.Set("canGoForward", state->can_go_forward);
  value.Set("canReload", state->can_reload);
  value.Set("panelOpensAbove", state->panel_opens_above);
  value.Set("loading", state->loading);
  value.Set("dockAtTop", state->dock_at_top);
  value.Set("dockRoom", static_cast<int>(state->dock_room));
  value.Set("tabRevision", state->tab_revision);
  value.Set("committedAppUrl", state->committed_app_url.value_or(""));
  if (state->verified_preview_project) {
    value.Set("verifiedPreviewProject", *state->verified_preview_project);
  }
  value.Set("canBindThreadTab", state->can_bind_thread_tab);
  if (const auto& policy = state->mode_policy) {
    base::ListValue allowed;
    for (const auto mode : policy->allowed) {
      allowed.Append(ModeName(mode));
    }
    value.Set("modePolicy",
              base::DictValue()
                  .Set("allowedModes", std::move(allowed))
                  .Set("defaultMode", ModeName(policy->default_mode))
                  .Set("currentMode", ModeName(policy->current_mode))
                  .Set("studio", policy->is_studio));
  }
  value.Set("dropMicAvailable", state->drop_mic_available);
  value.Set("dropMicRecording", state->drop_mic_recording);
  value.Set("runsAttention", state->runs_attention);
  value.Set("foregroundRunsAttention", state->foreground_runs_attention);
  value.Set("startupDevQueueAvailable", state->startup_dev_queue_available);
  value.Set("startupDevQueueJson", state->startup_dev_queue_json);
  if (state->context_token) {
    value.Set("contextToken", *state->context_token);
  }
  return base::Value(std::move(value));
}

base::DictValue PageSnapshot(
    const chrome::mojom::ThreadBindingSnapshot& snapshot) {
  base::DictValue page;
  page.Set("url", snapshot.url);
  page.Set("windowTitle", snapshot.window_title);
  page.Set("tabId", snapshot.tab_id);
  page.Set("hasSelection", snapshot.context_text.has_value());
  page.Set("selectedTextLength",
           static_cast<int>(snapshot.selected_text_length));
  if (snapshot.context_text) {
    page.Set("contextText", *snapshot.context_text);
  }
  if (snapshot.frame_url) {
    page.Set("frameUrl", *snapshot.frame_url);
  }
  if (snapshot.purpose) {
    base::DictValue purpose;
    const char* kind = "loose";
    switch (snapshot.purpose->kind) {
      case chrome::mojom::ThreadTabPurposeKind::kThread:
        kind = "thread";
        break;
      case chrome::mojom::ThreadTabPurposeKind::kTask:
        kind = "task";
        break;
      case chrome::mojom::ThreadTabPurposeKind::kLesson:
        kind = "lesson";
        break;
      case chrome::mojom::ThreadTabPurposeKind::kLoose:
        break;
    }
    purpose.Set("kind", kind);
    if (snapshot.purpose->id) {
      purpose.Set("id", *snapshot.purpose->id);
    }
    page.Set("purpose", std::move(purpose));
  }
  return page;
}

}  // namespace

ComposerBindings::ComposerBindings(content::RenderFrame* frame)
    : RenderFrameObserver(frame) {}

ComposerBindings::~ComposerBindings() = default;

void ComposerBindings::DidCreateScriptContext(v8::Local<v8::Context> context,
                                              int32_t world_id) {
  if (world_id != 0 || !render_frame()->IsMainFrame() ||
      (!base::FeatureList::IsEnabled(chrome::features::kMagicanComposerBar) &&
       !chrome::features::IsMagicanComposerPanelEnabled())) {
    return;
  }
  const GURL url(render_frame()->GetWebFrame()->GetDocument().Url());
  if (!chrome::IsPackagedMagicanUiUrl(url) || url.path() != "/composer" ||
      url.has_query()) {
    return;
  }
  Reset();
  context_.Reset(v8::Isolate::GetCurrent(), context);
  Probe();
}

void ComposerBindings::WillReleaseScriptContext(v8::Local<v8::Context> context,
                                                int32_t world_id) {
  if (world_id == 0 && !context_.IsEmpty() &&
      context_.Get(v8::Isolate::GetCurrent()) == context) {
    Reset();
  }
}

void ComposerBindings::DidFinishLoad() {
  if (!context_.IsEmpty() && !installed_) {
    Probe();
  }
}

void ComposerBindings::OnDestruct() {
  delete this;
}

void ComposerBindings::Reset() {
  weak_factory_.InvalidateWeakPtrs();
  listener_.Reset();
  client_.reset();
  host_.reset();
  context_.Reset();
  floor_link_offer_id_.clear();
  floor_link_delivery_token_.clear();
  installed_ = false;
}

void ComposerBindings::Probe() {
  if (!host_.is_bound() || !host_.is_connected()) {
    host_.reset();
    render_frame()->GetBrowserInterfaceBroker().GetInterface(
        host_.BindNewPipeAndPassReceiver());
  }
  host_->Probe(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
      base::BindOnce(&ComposerBindings::Install, weak_factory_.GetWeakPtr()),
      false, false));
}

void ComposerBindings::Install(bool admitted, bool panel) {
  if (!admitted || installed_ || context_.IsEmpty()) {
    return;
  }
  auto* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  auto context = context_.Get(isolate);
  v8::Context::Scope entered(context);
  v8::MicrotasksScope microtasks(context,
                                 v8::MicrotasksScope::kDoNotRunMicrotasks);
  v8::TryCatch try_catch(isolate);
  v8::Local<v8::Function> native;
  v8::Local<v8::Script> script;
  v8::Local<v8::Value> factory;
  if (!gin::CreateFunctionTemplate(
           isolate, base::BindRepeating(&ComposerBindings::Invoke,
                                        weak_factory_.GetWeakPtr()))
           ->GetFunction(context)
           .ToLocal(&native) ||
      !v8::Script::Compile(context, gin::StringToV8(isolate, kInstall))
           .ToLocal(&script) ||
      !script->Run(context).ToLocal(&factory) || !factory->IsFunction()) {
    return;
  }
  v8::Local<v8::Value> args[] = {
      native, v8::Boolean::New(isolate, panel),
      v8::Boolean::New(isolate, BUILDFLAG(IS_MAC)),
      v8::Boolean::New(isolate, BUILDFLAG(IS_LINUX))};
  v8::Local<v8::Value> result;
  installed_ = factory.As<v8::Function>()
                   ->Call(context, v8::Undefined(isolate), 4, args)
                   .ToLocal(&result) &&
               result->IsTrue();
}

void ComposerBindings::Invoke(gin::Arguments* args) {
  std::string method;
  if (!host_.is_bound() || !args->GetNext(&method)) {
    return;
  }
  auto* isolate = args->isolate();
  if (method == "connect" || method == "getState") {
    v8::Local<v8::Function> callback;
    if (!args->GetNext(&callback)) {
      return;
    }
    if (method == "connect") {
      listener_.Reset(isolate, callback);
      if (!client_.is_bound()) {
        host_->SetClient(client_.BindNewPipeAndPassRemote());
      }
    } else {
      host_->GetState(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&ComposerBindings::ResolveState,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Function>(isolate, callback)),
          mojom::ComposerTabStatePtr()));
    }
  } else if (method == "readRecovery") {
    v8::Local<v8::Function> callback;
    if (args->GetNext(&callback)) {
      host_->ReadRecovery(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&ComposerBindings::ResolveString,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Function>(isolate, callback)),
          std::string()));
    }
  } else if (method == "queueStartupDev") {
    std::string revision, principal, workspace, project, text;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&principal) &&
        args->GetNext(&workspace) && args->GetNext(&project) &&
        args->GetNext(&text) && args->GetNext(&callback)) {
      host_->QueueStartupDev(
          revision, principal, workspace, project, text,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveAccept,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              false));
    }
  } else if (method == "retryRecovery") {
    std::string ticket;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&ticket) && args->GetNext(&callback)) {
      host_->RetryRecovery(
          ticket,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveAccept,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              false));
    }
  } else if (method == "finishFeedConversation") {
    std::string id;
    bool accepted;
    if (args->GetNext(&id) && id.size() == 32 && args->GetNext(&accepted)) {
      host_->FinishFeedConversation(id, accepted);
    }
  } else if (method == "prepareFloorLinkDraft") {
    std::string id;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&id) && id.size() == 32 && args->GetNext(&callback)) {
      host_->PrepareFloorLinkDraft(
          id, mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                  base::BindOnce(&ComposerBindings::ResolveAccept,
                                 weak_factory_.GetWeakPtr(),
                                 v8::Global<v8::Function>(isolate, callback)),
                  false));
    }
  } else if (method == "finishFloorLinkDraft") {
    std::string id;
    bool ready;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&id) && id.size() == 32 && args->GetNext(&ready) &&
        args->GetNext(&callback)) {
      host_->FinishFloorLinkDraft(
          id, ready,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveFloorLinkAuthorization,
                             weak_factory_.GetWeakPtr(), id,
                             v8::Global<v8::Function>(isolate, callback)),
              std::string()));
    }
  } else if (method == "commitFloorLinkDraft") {
    std::string id;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&id) && id.size() == 32 && args->GetNext(&callback)) {
      auto reply = v8::Global<v8::Function>(isolate, callback);
      if (id != floor_link_offer_id_ || floor_link_delivery_token_.empty()) {
        ResolveAccept(std::move(reply), false);
        return;
      }
      host_->CommitFloorLinkDraft(
          id, std::exchange(floor_link_delivery_token_, std::string()),
          mojo::WrapCallbackWithDropHandler(
              base::BindOnce(&ComposerBindings::ResolveAccept,
                             weak_factory_.GetWeakPtr(), std::move(reply)),
              base::BindOnce(&ComposerBindings::ResolveUnknownFloorLinkCommit,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback))));
    }
  } else if (method == "validateAskAcrossGroup") {
    std::string id, group_token;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&id) && id.size() == 32 &&
        args->GetNext(&group_token) && group_token.size() == 32 &&
        args->GetNext(&callback)) {
      host_->ValidateAskAcrossGroup(
          id, group_token,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveAccept,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              false));
    }
  } else if (method == "prepareStudioDraft") {
    std::string id;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&id) && id.size() == 32 && args->GetNext(&callback)) {
      host_->PrepareStudioDraft(
          id, mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                  base::BindOnce(&ComposerBindings::ResolveAccept,
                                 weak_factory_.GetWeakPtr(),
                                 v8::Global<v8::Function>(isolate, callback)),
                  false));
    }
  } else if (method == "finishStudioDraft") {
    std::string id;
    bool delivered;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&id) && id.size() == 32 && args->GetNext(&delivered) &&
        args->GetNext(&callback)) {
      host_->FinishStudioDraft(
          id, delivered,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveAccept,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              false));
    }
  } else if (method == "readPageContext") {
    v8::Local<v8::Function> callback;
    if (args->GetNext(&callback)) {
      host_->ReadPageContext(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&ComposerBindings::ResolvePageContext,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Function>(isolate, callback)),
          mojom::ComposerPageContextPtr()));
    }
  } else if (method == "readPageTextOptIn") {
    v8::Local<v8::Function> callback;
    if (args->GetNext(&callback)) {
      host_->ReadPageTextOptIn(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&ComposerBindings::ResolveAccept,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Function>(isolate, callback)),
          false));
    }
  } else if (method == "setPageTextOptIn") {
    bool enabled;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&enabled) && args->GetNext(&callback)) {
      host_->SetPageTextOptIn(
          enabled, mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                       base::BindOnce(&ComposerBindings::ResolveAccept,
                                      weak_factory_.GetWeakPtr(),
                                      v8::Global<v8::Function>(isolate, callback)),
                       false));
    }
  } else if (method == "readPageText") {
    std::string revision;
    std::string engine_origin;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&engine_origin) &&
        args->GetNext(&callback)) {
      host_->ReadPageText(
          revision, engine_origin,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolvePageText,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              std::string(), std::string()));
    }
  } else if (method == "confirmPageTextRoute") {
    std::string permit;
    std::string engine_origin;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&permit) && args->GetNext(&engine_origin) &&
        args->GetNext(&callback)) {
      host_->ConfirmPageTextRoute(
          permit, engine_origin,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveAccept,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              false));
    }
  } else if (method == "readTapeExecution") {
    std::string revision;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&callback)) {
      host_->ReadTapeExecution(
          revision,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveString,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              std::string()));
    }
  } else if (method == "branchTapeFromWindow") {
    std::string revision;
    std::string execution;
    std::string observation;
    std::string body;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&execution) &&
        args->GetNext(&observation) && args->GetNext(&body) &&
        args->GetNext(&callback)) {
      host_->BranchTapeFromWindow(
          revision, execution, observation, body,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveString,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              std::string()));
    }
  } else if (method == "readLinuxWorkspaceTapePage" ||
             method == "readLinuxWorkspaceTapeFrame" ||
             method == "actLinuxWorkspaceTapeEnding") {
    std::string revision;
    std::string execution;
    std::string selector;
    std::string detail;
    v8::Local<v8::Function> callback;
    const bool page = method == "readLinuxWorkspaceTapePage";
    if (args->GetNext(&revision) && args->GetNext(&execution) &&
        args->GetNext(&selector) && (page || args->GetNext(&detail)) &&
        args->GetNext(&callback)) {
      auto reply = mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&ComposerBindings::ResolveString,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Function>(isolate, callback)),
          std::string());
      if (page) {
        host_->ReadLinuxWorkspaceTapePage(revision, execution, selector,
                                          std::move(reply));
      } else if (method == "readLinuxWorkspaceTapeFrame") {
        host_->ReadLinuxWorkspaceTapeFrame(revision, execution, selector,
                                           detail, std::move(reply));
      } else {
        host_->ActLinuxWorkspaceTapeEnding(revision, execution, selector,
                                           detail, std::move(reply));
      }
    }
  } else if (method == "readLinuxWorkspaceTape") {
    std::string revision;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&callback)) {
      host_->ReadLinuxWorkspaceTape(
          revision,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveString,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              std::string()));
    }
  } else if (method == "reportDisplayedRun") {
    std::string revision;
    std::string id;
    if (args->GetNext(&revision) && args->GetNext(&id)) {
      host_->ReportDisplayedRun(revision, id);
    }
  } else if (method == "setTutorPageCoach") {
    std::string revision;
    std::string cue;
    if (args->GetNext(&revision) && args->GetNext(&cue)) {
      host_->SetTutorPageCoach(revision, cue);
    }
  } else if (method == "readTutorPageDigest") {
    std::string revision;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&callback)) {
      host_->ReadTutorPageDigest(
          revision,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveString,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              std::string()));
    }
  } else if (method == "revealTutorControl") {
    std::string revision;
    std::string stage;
    std::string step;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&stage) &&
        args->GetNext(&step) && args->GetNext(&callback)) {
      host_->RevealTutorControl(
          revision, stage, step,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveAccept,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              false));
    }
  } else if (method == "mintOriginalLessonGrant") {
    std::string approval;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&approval) && args->GetNext(&callback)) {
      host_->MintOriginalLessonGrant(
          approval,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveString,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              std::string()));
    }
  } else if (method == "reportDropMicMounted") {
    std::string revision;
    bool mounted;
    if (args->GetNext(&revision) && args->GetNext(&mounted)) {
      host_->ReportDropMicMounted(revision, mounted);
    }
  } else if (method == "toggleDropMic") {
    std::string revision;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&callback)) {
      host_->ToggleDropMic(
          revision, mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                        base::BindOnce(&ComposerBindings::ResolveAccept,
                                       weak_factory_.GetWeakPtr(),
                                       v8::Global<v8::Function>(isolate, callback)),
                        false));
    }
  } else if (method == "armSelection") {
    std::string revision;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&callback)) {
      host_->ArmSelection(
          revision,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveAccept,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              false));
    }
  } else if (method == "captureTabView") {
    std::string revision;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&callback)) {
      host_->CaptureTabView(
          revision,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveTabCapture,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              mojom::ComposerTabCapturePtr()));
    }
  } else if (method == "submitGoSplit") {
    std::string text;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&text) && args->GetNext(&callback)) {
      host_->SubmitGoSplit(
          text, mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                    base::BindOnce(&ComposerBindings::ResolveThreadFollow,
                                   weak_factory_.GetWeakPtr(),
                                   v8::Global<v8::Function>(isolate, callback)),
                    false));
    }
  } else if (method == "claimCapturedAsk" || method == "readCapturedAsk") {
    std::string id;
    v8::Local<v8::Function> callback;
    if (!args->GetNext(&id) || id.size() != 32 || !args->GetNext(&callback)) {
      return;
    }
    if (method == "claimCapturedAsk") {
      host_->ClaimCapturedAsk(
          id, mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                  base::BindOnce(&ComposerBindings::ResolveCapturedAsk,
                                 weak_factory_.GetWeakPtr(),
                                 v8::Global<v8::Function>(isolate, callback)),
                  mojom::ComposerCapturedAskPreviewPtr()));
    } else {
      host_->ReadCapturedAsk(
          id, mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                  base::BindOnce(&ComposerBindings::ResolveThreadTab,
                                 weak_factory_.GetWeakPtr(),
                                 v8::Global<v8::Function>(isolate, callback)),
                  mojom::ComposerThreadBindingPtr()));
    }
  } else if (method == "reportCapturedAsk") {
    std::string id;
    std::string session_id;
    bool live;
    if (args->GetNext(&id) && id.size() == 32 &&
        args->GetNext(&session_id) && session_id.size() <= 256 &&
        args->GetNext(&live)) {
      host_->ReportCapturedAsk(id, session_id, live);
    }
  } else if (method == "captureThreadTab") {
    bool follow;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&follow) && args->GetNext(&callback)) {
      host_->CaptureThreadTab(
          follow,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveThreadTab,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              mojom::ComposerThreadBindingPtr()));
    }
  } else if (method == "readThreadTab" || method == "setThreadTabFollow") {
    std::string id;
    bool flag;
    v8::Local<v8::Function> callback;
    if (!args->GetNext(&id) || !args->GetNext(&flag) ||
        !args->GetNext(&callback)) {
      return;
    }
    if (method == "readThreadTab") {
      host_->ReadThreadTab(
          id, flag,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveThreadTab,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              mojom::ComposerThreadBindingPtr()));
    } else {
      host_->SetThreadTabFollow(
          id, flag,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveThreadFollow,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              false));
    }
  } else if (method == "releaseThreadTab") {
    std::string id;
    if (args->GetNext(&id)) {
      host_->ReleaseThreadTab(id);
    }
  } else if (method == "suggest") {
    std::string text;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&text) && args->GetNext(&callback)) {
      host_->Suggest(
          text, mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                    base::BindOnce(&ComposerBindings::ResolveSuggestions,
                                   weak_factory_.GetWeakPtr(),
                                   v8::Global<v8::Function>(isolate, callback)),
                    mojom::ComposerGoSuggestionsPtr()));
    }
  } else if (method == "editGo") {
    std::string text;
    std::string keyword;
    uint32_t start;
    uint32_t end;
    bool composing;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&text) && args->GetNext(&start) && args->GetNext(&end) &&
        args->GetNext(&composing) && args->GetNext(&keyword) &&
        args->GetNext(&callback)) {
      host_->EditGo(
          text, start, end, composing, keyword,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveSuggestions,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              mojom::ComposerGoSuggestionsPtr()));
    }
  } else if (method == "acceptGoMatch") {
    std::string token;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&token) && args->GetNext(&callback)) {
      host_->AcceptGoMatch(
          token,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&ComposerBindings::ResolveAccept,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(isolate, callback)),
              false));
    }
  } else if (method == "submitGo") {
    std::string text;
    std::string keyword;
    if (args->GetNext(&text) && args->GetNext(&keyword)) {
      host_->SubmitGo(text, keyword);
    }
  } else if (method == "searchWeb") {
    std::string text;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&text) && args->GetNext(&callback)) {
      host_->SearchWeb(
          text, mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                    base::BindOnce(&ComposerBindings::ResolveAccept,
                                   weak_factory_.GetWeakPtr(),
                                   v8::Global<v8::Function>(isolate, callback)),
                    false));
    }
  } else if (method == "openDrawOverlay") {
    v8::Local<v8::Function> callback;
    if (args->GetNext(&callback)) {
      host_->OpenDrawOverlay(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&ComposerBindings::ResolveAccept,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Function>(isolate, callback)),
          false));
    }
  } else if (method == "openDevStudio" || method == "openDevStudioPreview" ||
             method == "openDevStudioDiff" ||
             method == "openDevStudioTerminal") {
    std::string project;
    std::string task;
    std::string selector;
    std::string terminal_session;
    v8::Local<v8::Function> callback;
    const bool open_diff = method == "openDevStudioDiff";
    const bool open_terminal = method == "openDevStudioTerminal";
    if (args->GetNext(&project) && args->GetNext(&task) &&
        (!(open_diff || open_terminal) || args->GetNext(&selector)) &&
        (!open_terminal || args->GetNext(&terminal_session)) &&
        args->GetNext(&callback)) {
      auto reply = mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&ComposerBindings::ResolveAccept,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Function>(isolate, callback)),
          false);
      if (open_diff) {
        host_->OpenDevStudioDiff(project, task, selector, std::move(reply));
      } else if (open_terminal) {
        host_->OpenDevStudioTerminal(
            project, task, selector,
            terminal_session.empty()
                ? std::nullopt
                : std::make_optional(std::move(terminal_session)),
            std::move(reply));
      } else if (method == "openDevStudioPreview") {
        host_->OpenDevStudioPreview(project, task, std::move(reply));
      } else {
        host_->OpenDevStudio(
            project,
            task.empty() ? std::nullopt : std::make_optional(std::move(task)),
            std::move(reply));
      }
    }
  } else if (method == "setGoKeyword") {
    std::string keyword;
    if (args->GetNext(&keyword)) {
      host_->SetGoKeyword(keyword);
    }
  } else if (method == "dragGoSite") {
    std::string presentation;
    if (args->GetNext(&presentation)) {
      host_->DragGoSite(presentation);
    }
  } else if (method == "endGoEdit") {
    host_->EndGoEdit();
  } else if (method == "navigate") {
    std::string text;
    if (args->GetNext(&text)) {
      host_->Navigate(text);
    }
  } else if (method == "reportHeight") {
    uint32_t pixels;
    if (args->GetNext(&pixels)) {
      host_->ReportHeight(pixels);
    }
  } else if (method == "reportDockWidth") {
    uint32_t pixels;
    if (args->GetNext(&pixels)) {
      host_->ReportDockWidth(pixels);
    }
  } else if (method == "reportAddressAnchor") {
    std::vector<uint32_t> rect;
    if (args->GetNext(&rect)) {
      if (rect.empty()) {
        host_->ReportAddressAnchor(nullptr);
      } else if (rect.size() == 4) {
        host_->ReportAddressAnchor(
            mojom::ComposerDockRegion::New(rect[0], rect[1], rect[2], rect[3]));
      }
    }
  } else if (method == "reportStudioModeAnchor") {
    std::string revision;
    std::vector<uint32_t> rect;
    if (args->GetNext(&revision) && args->GetNext(&rect)) {
      if (rect.empty()) {
        host_->ReportStudioModeAnchor(revision, nullptr);
      } else if (rect.size() == 4) {
        host_->ReportStudioModeAnchor(
            revision,
            mojom::ComposerDockRegion::New(rect[0], rect[1], rect[2], rect[3]));
      }
    }
  } else if (method == "reportDockRegions") {
    std::vector<uint32_t> values;
    constexpr size_t kFields = 4;
    if (!args->GetNext(&values) ||
        values.size() > mojom::kMaxComposerFloorDockRegions * kFields ||
        values.size() % kFields != 0) {
      return;
    }
    std::vector<mojom::ComposerDockRegionPtr> regions;
    for (size_t i = 0; i < values.size(); i += kFields) {
      regions.push_back(mojom::ComposerDockRegion::New(
          values[i], values[i + 1], values[i + 2], values[i + 3]));
    }
    host_->ReportDockRegions(std::move(regions));
  } else if (method == "reportPanelEnvelope") {
    uint32_t height;
    uint32_t above;
    bool quick_chat_open;
    if (args->GetNext(&height) && args->GetNext(&above) &&
        args->GetNext(&quick_chat_open)) {
      host_->ReportPanelEnvelope(height, above, quick_chat_open);
    }
  } else if (method == "getPanelRoom") {
    v8::Local<v8::Function> callback;
    if (args->GetNext(&callback)) {
      host_->GetPanelRoom(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&ComposerBindings::ResolvePanelRoom,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Function>(isolate, callback)),
          mojom::ComposerPanelRoomPtr()));
    }
  } else if (method == "adjustPanelPosition") {
    bool reset;
    if (args->GetNext(&reset)) {
      host_->AdjustPanelPosition(reset);
    }
  } else if (method == "reportPanelVoice") {
    bool dictate, active, speaking;
    std::string mode;
    if (args->GetNext(&dictate) && args->GetNext(&active) &&
        args->GetNext(&speaking) && args->GetNext(&mode)) {
      using Face = mojom::ComposerPanelFace;
      if (mode == "go" || mode == "do" || mode == "teach") {
        bool remember_orb = false;
        const bool resting_orb =
            !active && args->GetNext(&remember_orb) && remember_orb;
        const Face face = resting_orb       ? Face::kOrb
                          : mode == "go"    ? Face::kGlobe
                          : mode == "teach" ? Face::kTutor
                                            : Face::kChat;
        host_->ReportPanelVoice(dictate && !resting_orb, active, speaking,
                                face);
      }
    }
  } else if (method == "reportExpanded") {
    bool expanded;
    if (args->GetNext(&expanded)) {
      host_->ReportPanelExpanded(expanded);
    }
  } else if (method == "newTab") {
    host_->NewTab();
  } else if (method == "back") {
    host_->Back();
  } else if (method == "forward") {
    host_->Forward();
  } else if (method == "reload") {
    host_->Reload();
  } else if (method == "stop") {
    host_->Stop();
  } else if (method == "focusPage") {
    host_->FocusPage();
  } else if (method == "focusDock") {
    host_->FocusDock();
  } else if (method == "showPageInfo") {
    host_->ShowPageInfo();
  } else if (method == "activateSuggestion") {
    std::string url;
    if (args->GetNext(&url)) {
      host_->ActivateSuggestion(url);
    }
  } else if (method == "reportGoAnchors") {
    std::string presentation;
    std::vector<uint32_t> values;
    constexpr size_t kFields = 5;
    if (!args->GetNext(&presentation) || !args->GetNext(&values) ||
        values.size() > 96 * kFields || values.size() % kFields != 0) {
      return;
    }
    std::vector<mojom::ComposerGoAnchorPtr> anchors;
    for (size_t index = 0; index < values.size(); index += kFields) {
      anchors.push_back(mojom::ComposerGoAnchor::New(
          values[index], values[index + 1], values[index + 2],
          values[index + 3], values[index + 4]));
    }
    host_->ReportGoAnchors(presentation, std::move(anchors));
  } else if (method == "activateGoControl") {
    std::string presentation;
    std::string trigger;
    uint32_t id;
    if (args->GetNext(&presentation) && args->GetNext(&id) &&
        args->GetNext(&trigger) &&
        (trigger == "pointer" || trigger == "keyboard")) {
      host_->ActivateGoControl(presentation, id,
                               trigger == "pointer"
                                   ? mojom::ComposerGoTrigger::kPointer
                                   : mojom::ComposerGoTrigger::kKeyboard);
    }
  } else if (method == "finishRunBarRequest") {
    std::string request_id;
    bool opened = false;
    if (args->GetNext(&request_id) && request_id.size() == 32 &&
        args->GetNext(&opened)) {
      host_->FinishRunBarRequest(request_id, opened);
    }
  } else if (method == "setMode") {
    std::string name;
    std::string motion_name;
    if (!args->GetNext(&name) || !args->GetNext(&motion_name)) {
      return;
    }
    using Mode = mojom::ComposerMode;
    using Motion = mojom::ComposerMotion;
    Mode mode;
    if (name == "go") {
      mode = Mode::kGo;
    } else if (name == "do") {
      mode = Mode::kDo;
    } else if (name == "teach") {
      mode = Mode::kTeach;
    } else if (name == "dev") {
      mode = Mode::kDev;
    } else if (name == "command") {
      mode = Mode::kCommand;
    } else if (name == "answer") {
      mode = Mode::kAnswer;
    } else {
      return;
    }
    const Motion motion = motion_name == "full"   ? Motion::kFull
                          : motion_name == "calm" ? Motion::kCalm
                                                  : Motion::kStill;
    std::string tab_revision;
    args->GetNext(&tab_revision);
    if (tab_revision.size() > 64) {
      return;
    }
    host_->SetMode(mode, motion,
                   tab_revision.empty() ? std::nullopt
                                        : std::make_optional(tab_revision));
  } else if (method == "setDockAtTop") {
    bool top;
    if (args->GetNext(&top)) {
      host_->SetDockAtTop(top);
    }
  }
}

void ComposerBindings::Call(v8::Global<v8::Function>& callback,
                            std::string_view event,
                            base::Value value) {
  if (callback.IsEmpty() || context_.IsEmpty()) {
    return;
  }
  auto* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  auto context = context_.Get(isolate);
  v8::Context::Scope entered(context);
  v8::MicrotasksScope microtasks(context,
                                 v8::MicrotasksScope::kDoNotRunMicrotasks);
  v8::TryCatch try_catch(isolate);
  std::array<v8::Local<v8::Value>, 2> values;
  auto converter = content::V8ValueConverter::Create();
  int count = 0;
  if (!event.empty()) {
    values[count++] = gin::StringToV8(isolate, event);
  }
  values[count++] = converter->ToV8Value(value, context);
  std::ignore = callback.Get(isolate)->Call(context, v8::Undefined(isolate),
                                            count, values.data());
}

void ComposerBindings::ResolveCapturedAsk(
    v8::Global<v8::Function> reply,
    mojom::ComposerCapturedAskPreviewPtr preview) {
  if (!preview) {
    Call(reply, {}, base::Value());
    return;
  }
  base::DictValue value;
  if (preview->selection_preview) {
    value.Set("selection", std::move(*preview->selection_preview));
  }
  value.Set("selectionLength", static_cast<int>(preview->selection_length));
  Call(reply, {}, base::Value(std::move(value)));
}

void ComposerBindings::ResolveThreadTab(
    v8::Global<v8::Function> reply,
    mojom::ComposerThreadBindingPtr binding) {
  if (!binding) {
    Call(reply, {}, base::Value());
    return;
  }
  base::DictValue value;
  value.Set("id", binding->id);
  value.Set("snapshot", PageSnapshot(*binding->snapshot));
  Call(reply, {}, base::Value(std::move(value)));
}

void ComposerBindings::ResolvePageContext(
    v8::Global<v8::Function> reply,
    mojom::ComposerPageContextPtr context) {
  if (!context) {
    Call(reply, {}, base::Value());
    return;
  }
  base::ListValue tabs;
  for (const auto& tab : context->other_tabs) {
    base::DictValue value;
    value.Set("id", tab->id);
    value.Set("url", tab->url);
    value.Set("title", tab->title);
    value.Set("tabId", tab->tab_id);
    tabs.Append(std::move(value));
  }
  base::DictValue value;
  value.Set("revision", context->revision);
  value.Set("page", PageSnapshot(*context->page));
  value.Set("canonicalUrl", context->canonical_url);
  value.Set("ogUrl", context->og_url);
  value.Set("otherTabs", std::move(tabs));
  if (const auto& pick = context->picked_element) {
    value.Set("elementOnly", true);
    value.Set("pickedElement", base::DictValue()
                                   .Set("frameUrl", pick->frame_url)
                                   .Set("tag", pick->tag)
                                   .Set("selector", pick->selector)
                                   .Set("text", pick->text));
  }
  Call(reply, {}, base::Value(std::move(value)));
}

namespace {

base::DictValue TabCaptureValue(const mojom::ComposerTabCapture& capture) {
  return base::DictValue()
      .Set("mimeType", capture.mime_type)
      .Set("data", capture.data_base64)
      .Set("width", static_cast<int>(capture.width))
      .Set("height", static_cast<int>(capture.height))
      .Set("tabRevision", capture.tab_revision);
}

}  // namespace

void ComposerBindings::ResolveTabCapture(v8::Global<v8::Function> reply,
                                         mojom::ComposerTabCapturePtr capture) {
  Call(reply, {},
       capture ? base::Value(TabCaptureValue(*capture)) : base::Value());
}

void ComposerBindings::ResolveThreadFollow(v8::Global<v8::Function> reply,
                                           bool applied) {
  Call(reply, {}, base::Value(applied));
}

void ComposerBindings::ResolveString(v8::Global<v8::Function> reply,
                                     const std::string& value) {
  Call(reply, {}, base::Value(value));
}

void ComposerBindings::ResolvePageText(v8::Global<v8::Function> reply,
                                       const std::string& text,
                                       const std::string& permit) {
  base::DictValue value;
  value.Set("text", text);
  value.Set("permit", permit);
  Call(reply, {}, base::Value(std::move(value)));
}

void ComposerBindings::ResolveState(v8::Global<v8::Function> reply,
                                    mojom::ComposerTabStatePtr state) {
  Call(reply, {}, TabState(std::move(state)));
}

void ComposerBindings::ResolvePanelRoom(v8::Global<v8::Function> reply,
                                        mojom::ComposerPanelRoomPtr room) {
  if (!room) {
    Call(reply, {}, base::Value());
    return;
  }
  Call(reply, {}, PanelRoomValue(*room));
}

void ComposerBindings::ResolveSuggestions(
    v8::Global<v8::Function> reply,
    mojom::ComposerGoSuggestionsPtr suggestions) {
  base::ListValue matches;
  if (suggestions) {
    for (const auto& match : suggestions->matches) {
      base::DictValue value;
      value.Set("kind", match->kind);
      value.Set("title", match->title);
      value.Set("url", match->url);
      value.Set("hint", match->hint);
      value.Set("fillIntoEdit", match->fill_into_edit);
      value.Set("inlineAutocompletion", match->inline_autocompletion);
      value.Set("editToken", match->edit_token);
      value.Set("keywordHint", match->keyword_hint);
      value.Set("isSearch", match->is_search);
      matches.Append(std::move(value));
    }
  }
  base::DictValue result;
  result.Set("matches", std::move(matches));
  result.Set("isAddress", suggestions && suggestions->is_address);
  Call(reply, {}, base::Value(std::move(result)));
}

void ComposerBindings::ResolveAccept(v8::Global<v8::Function> reply,
                                     bool accepted) {
  Call(reply, {}, base::Value(accepted));
}

void ComposerBindings::ResolveFloorLinkAuthorization(
    const std::string& request_id,
    v8::Global<v8::Function> reply,
    const std::string& delivery_token) {
  const bool authorized =
      request_id == floor_link_offer_id_ && !delivery_token.empty();
  if (authorized) {
    floor_link_delivery_token_ = delivery_token;
  }
  ResolveAccept(std::move(reply), authorized);
}

void ComposerBindings::ResolveUnknownFloorLinkCommit(
    v8::Global<v8::Function> reply) {
  // A missing response cannot prove refusal. The source may already have
  // committed and cleaned its URL, leaving only the floor's scoped copy.
  Call(reply, {}, base::Value());
}

void ComposerBindings::OnPageInteraction(const std::string& tab_revision,
                                         bool is_scroll) {
  base::DictValue event;
  event.Set("tabRevision", tab_revision);
  event.Set("kind", is_scroll ? "scroll" : "pointer");
  Call(listener_, "pageInteraction", base::Value(std::move(event)));
}

void ComposerBindings::OnPanelRoom(mojom::ComposerPanelRoomPtr room) {
  Call(listener_, "panelRoom", PanelRoomValue(*room));
}

void ComposerBindings::OnFeedConversation(const std::string& request_id,
                                          const std::string& session_id,
                                          const std::string& tab_revision,
                                          const std::string& principal,
                                          const std::string& workspace,
                                          int64_t expires_at_ms) {
  Call(listener_, "feedConversation",
       base::Value(base::DictValue()
                       .Set("requestId", request_id)
                       .Set("sessionId", session_id)
                       .Set("tabRevision", tab_revision)
                       .Set("scope", base::DictValue()
                                         .Set("principal", principal)
                                         .Set("workspace", workspace))
                       .Set("expiresAt", static_cast<double>(expires_at_ms))));
}

void ComposerBindings::OnFeedQuickStart(const std::string& request_id,
                                        mojom::ComposerMode mode,
                                        const std::string& tab_revision,
                                        const std::string& principal,
                                        const std::string& workspace,
                                        int64_t expires_at_ms,
                                        bool blank) {
  Call(listener_, "feedQuickStart",
       base::Value(base::DictValue()
                       .Set("requestId", request_id)
                       .Set("mode", ModeName(mode))
                       .Set("blank", blank)
                       .Set("tabRevision", tab_revision)
                       .Set("scope", base::DictValue()
                                         .Set("principal", principal)
                                         .Set("workspace", workspace))
                       .Set("expiresAt", static_cast<double>(expires_at_ms))));
}

void ComposerBindings::OnFeedDraft(const std::string& request_id,
                                   mojom::ComposerMode mode,
                                   const std::string& text,
                                   const std::string& tab_revision,
                                   const std::string& principal,
                                   const std::string& workspace,
                                   int64_t expires_at_ms,
                                   const std::string& group_context_json) {
  base::DictValue payload =
      base::DictValue()
          .Set("requestId", request_id)
          .Set("mode", ModeName(mode))
          .Set("text", text)
          .Set("tabRevision", tab_revision)
          .Set("scope", base::DictValue()
                            .Set("principal", principal)
                            .Set("workspace", workspace))
          .Set("expiresAt", static_cast<double>(expires_at_ms));
  if (!group_context_json.empty()) {
    payload.Set("groupContextJson", group_context_json);
  }
  Call(listener_, "feedDraft", base::Value(std::move(payload)));
}

void ComposerBindings::OnFloorLinkDraft(const std::string& request_id,
                                        const std::string& text,
                                        const std::string& tab_revision,
                                        const std::string& principal,
                                        const std::string& workspace,
                                        int64_t expires_at_ms) {
  if (floor_link_offer_id_ != request_id) {
    floor_link_offer_id_ = request_id;
    floor_link_delivery_token_.clear();
  }
  Call(listener_, "floorLinkDraft",
       base::Value(base::DictValue()
                       .Set("requestId", request_id)
                       .Set("text", text)
                       .Set("tabRevision", tab_revision)
                       .Set("scope", base::DictValue()
                                         .Set("principal", principal)
                                         .Set("workspace", workspace))
                       .Set("expiresAt", static_cast<double>(expires_at_ms))));
}

void ComposerBindings::OnScreenAskDraft(const std::string& request_id,
                                        const std::string& text,
                                        const std::string& tab_revision,
                                        const std::string& principal,
                                        const std::string& workspace,
                                        int64_t expires_at_ms,
                                        mojom::ComposerTabCapturePtr capture) {
  if (!capture) {
    return;
  }
  Call(listener_, "screenAskDraft",
       base::Value(base::DictValue()
                       .Set("requestId", request_id)
                       .Set("mode", "do")
                       .Set("text", text)
                       .Set("tabRevision", tab_revision)
                       .Set("scope", base::DictValue()
                                         .Set("principal", principal)
                                         .Set("workspace", workspace))
                       .Set("expiresAt", static_cast<double>(expires_at_ms))
                       .Set("capture", TabCaptureValue(*capture))));
}

void ComposerBindings::OnStudioDraft(const std::string& request_id,
                                     const std::string& text,
                                     const std::string& studio_url,
                                     const std::string& tab_revision,
                                     const std::string& principal,
                                     const std::string& workspace,
                                     int64_t expires_at_ms,
                                     const std::string& context_json) {
  Call(listener_, "studioDraft",
       base::Value(base::DictValue()
                       .Set("requestId", request_id)
                       .Set("text", text)
                       .Set("studioUrl", studio_url)
                       .Set("contextJson", context_json)
                       .Set("tabRevision", tab_revision)
                       .Set("scope", base::DictValue()
                                         .Set("principal", principal)
                                         .Set("workspace", workspace))
                       .Set("expiresAt", static_cast<double>(expires_at_ms))));
}

void ComposerBindings::OnPreviewElementPicked(const std::string& tab_revision) {
  Call(listener_, "previewElementPicked", base::Value(tab_revision));
}

void ComposerBindings::OnFeedConversationCancelled(
    const std::string& request_id) {
  if (floor_link_offer_id_ == request_id) {
    floor_link_offer_id_.clear();
    floor_link_delivery_token_.clear();
  }
  Call(listener_, "feedConversationCancelled", base::Value(request_id));
}

void ComposerBindings::OnCapturedAsk(
    const std::string& request_id,
    const std::string& tab_revision,
    const std::string& principal,
    const std::string& workspace,
    int64_t expires_at_ms,
    const std::string& draft_prompt) {
  base::DictValue payload =
      base::DictValue()
          .Set("requestId", request_id)
          .Set("tabRevision", tab_revision)
          .Set("scope", base::DictValue()
                            .Set("principal", principal)
                            .Set("workspace", workspace))
          .Set("expiresAt", static_cast<double>(expires_at_ms));
  if (!draft_prompt.empty()) {
    payload.Set("draftPrompt", draft_prompt);
  }
  Call(listener_, "capturedAsk", base::Value(std::move(payload)));
}

void ComposerBindings::OnLoomConversation(
    const std::string& request_id,
    const std::string& kind,
    const std::string& id,
    const std::string& tab_revision,
    const std::string& principal,
    const std::string& workspace,
    int64_t expires_at_ms) {
  Call(listener_, "loomConversation",
       base::Value(base::DictValue()
                       .Set("requestId", request_id)
                       .Set("kind", kind)
                       .Set("id", id)
                       .Set("tabRevision", tab_revision)
                       .Set("scope", base::DictValue()
                                         .Set("principal", principal)
                                         .Set("workspace", workspace))
                       .Set("expiresAt", static_cast<double>(expires_at_ms))));
}

void ComposerBindings::OnTabState(mojom::ComposerTabStatePtr state) {
  Call(listener_, "tabState", TabState(std::move(state)));
}

void ComposerBindings::OnGoChrome(mojom::ComposerGoChromePtr chrome) {
  if (!chrome) {
    Call(listener_, "goChrome", base::Value());
    return;
  }
  base::ListValue controls;
  for (const auto& control : chrome->controls) {
    std::string_view kind;
    switch (control->kind) {
      case mojom::ComposerGoControlKind::kSite:
        kind = "site";
        break;
      case mojom::ComposerGoControlKind::kPermission:
        kind = "permission";
        break;
      case mojom::ComposerGoControlKind::kContentSetting:
        kind = "content-setting";
        break;
      case mojom::ComposerGoControlKind::kPageAction:
        kind = "page-action";
        break;
      case mojom::ComposerGoControlKind::kBookmark:
        kind = "bookmark";
        break;
      case mojom::ComposerGoControlKind::kCopyAddress:
        kind = "copy-address";
        break;
      case mojom::ComposerGoControlKind::kThisPage:
        kind = "this-page";
        break;
      case mojom::ComposerGoControlKind::kShare:
        kind = "share";
        break;
      case mojom::ComposerGoControlKind::kToolbar:
        kind = "toolbar";
        break;
      case mojom::ComposerGoControlKind::kProfile:
        kind = "profile";
        break;
      case mojom::ComposerGoControlKind::kExtensions:
        kind = "extensions";
        break;
    }
    base::DictValue item;
    item.Set("id", static_cast<double>(control->id));
    item.Set("kind", kind);
    item.Set("icon", control->icon);
    item.Set("label", control->label);
    item.Set("accessibleName", control->accessible_name);
    item.Set("enabled", control->enabled);
    item.Set("active", control->active);
    controls.Append(std::move(item));
  }
  base::DictValue snapshot;
  snapshot.Set("presentationId", chrome->presentation_id);
  snapshot.Set("controls", std::move(controls));
  Call(listener_, "goChrome", base::Value(std::move(snapshot)));
}

void ComposerBindings::OnSelection(const std::optional<std::string>& text,
                                   bool trimmed) {
  if (!text) {
    Call(listener_, "selection", base::Value());
    return;
  }
  base::DictValue selection;
  selection.Set("text", *text);
  selection.Set("trimmed", trimmed);
  Call(listener_, "selection", base::Value(std::move(selection)));
}

void ComposerBindings::OnFocusRequest(mojom::ComposerFocusReason reason) {
  Call(listener_, "focusRequest", base::Value(FocusName(reason)));
}

void ComposerBindings::OnGlance(const std::string& tab_revision,
                                uint32_t idea) {
  base::DictValue payload;
  payload.Set("tabRevision", tab_revision);
  payload.Set("idea", static_cast<int>(idea));
  Call(listener_, "glance", base::Value(std::move(payload)));
}

void ComposerBindings::OnModeRequest(const std::string& tab_revision,
                                     mojom::ComposerMode mode) {
  base::DictValue payload;
  payload.Set("tabRevision", tab_revision);
  payload.Set("mode", ModeName(mode));
  Call(listener_, "modeRequest", base::Value(std::move(payload)));
}

void ComposerBindings::OnRunBarRequest(const std::string& request_id,
                                       const std::string& tab_revision,
                                       mojom::ComposerMode mode,
                                       int64_t expires_at_ms) {
  Call(listener_, "runBarRequest",
       base::Value(base::DictValue()
                       .Set("requestId", request_id)
                       .Set("tabRevision", tab_revision)
                       .Set("mode", ModeName(mode))
                       .Set("expiresAt", static_cast<double>(expires_at_ms))));
}

void ComposerBindings::OnRunBarRequestCancelled(const std::string& request_id) {
  Call(listener_, "runBarRequestCancelled", base::Value(request_id));
}

}  // namespace magican
