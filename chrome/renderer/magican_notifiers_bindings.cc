// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican_notifiers_bindings.h"

#include <cstdint>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/values.h"
#include "chrome/common/magican_features.h"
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
#include "v8/include/v8-microtask-queue.h"
#include "v8/include/v8.h"

namespace magican {

namespace {

constexpr char kInstall[] = R"js(
  (invoke) => {
    const root = window.magican ?? {};
    if (window.magican == null) {
      Object.defineProperty(window, 'magican', { value: root });
    }
    if (typeof root !== 'object' || root.notifiers) return false;
    let requestedSheetOpening = 0;
    let activeSheetOpening = 0;
    let activeSheetAnimation = null;
    let openingObserver = null;
    let observedOpening = 0;
    const queuedSheetFrames = new Map();
    const cancelQueuedSheetFrames = opening => {
      const frames = queuedSheetFrames.get(opening);
      if (!frames) return;
      frames.forEach(frame => cancelAnimationFrame(frame));
      queuedSheetFrames.delete(opening);
    };
    const stopSheetOpeningObserver = opening => {
      if (observedOpening !== opening) return;
      openingObserver?.disconnect();
      openingObserver = null;
      observedOpening = 0;
    };
    const cancelSheetOpening = opening => {
      cancelQueuedSheetFrames(opening);
      if (requestedSheetOpening === opening) requestedSheetOpening = 0;
      if (activeSheetOpening === opening) {
        activeSheetAnimation?.cancel();
        activeSheetAnimation = null;
        activeSheetOpening = 0;
      }
      stopSheetOpeningObserver(opening);
    };
    const completeSheetOpening = (opening, animation) => {
      if (requestedSheetOpening !== opening ||
          activeSheetOpening !== opening || activeSheetAnimation !== animation) {
        return;
      }
      activeSheetAnimation = null;
      activeSheetOpening = 0;
      requestedSheetOpening = 0;
      stopSheetOpeningObserver(opening);
    };
    const watchSheetOpening = opening => {
      stopSheetOpeningObserver(observedOpening);
      observedOpening = opening;
      openingObserver = new MutationObserver(() => {
        const sheet = document.getElementById('notifiers-dropdown');
        if (requestedSheetOpening === opening &&
            (!sheet || sheet.dataset.magicanOpening !== String(opening))) {
          cancelSheetOpening(opening);
        }
      });
      openingObserver.observe(document.documentElement, {
        subtree: true, childList: true, attributes: true,
        attributeFilter: ['data-magican-opening'],
      });
    };
    const scheduleSheetFrame = (opening, callback) => {
      if (requestedSheetOpening !== opening) return;
      const frames = queuedSheetFrames.get(opening) ?? new Set();
      queuedSheetFrames.set(opening, frames);
      const frame = requestAnimationFrame(() => {
        frames.delete(frame);
        if (!frames.size) queuedSheetFrames.delete(opening);
        if (requestedSheetOpening === opening) callback();
      });
      frames.add(frame);
    };
    Object.defineProperty(root, 'notifiers', { value: Object.freeze({
      subscribe(listener) {
        if (typeof listener === 'function') invoke('subscribe', listener);
      },
      openReader(revision) {
        if (Number.isSafeInteger(revision)) invoke('openReader', revision);
      },
      openPageInfo(revision) {
        if (Number.isSafeInteger(revision)) invoke('openPageInfo', revision);
      },
      readPageContext(revision) {
        if (!Number.isSafeInteger(revision) || revision < 0 || revision > 0xffffffff) return Promise.resolve(null);
        return new Promise(resolve => {
          const timer = setTimeout(() => resolve(null), 2000);
          invoke('readPageContext', revision, value => { clearTimeout(timer); resolve(value); });
        });
      },
      async readWorkspaceRuns(revision) {
        if (!Number.isSafeInteger(revision) || revision < 0 || revision > 0xffffffff) return null;
        const json = await new Promise(resolve => {
          const timer = setTimeout(() => resolve(''), 5000);
          invoke('readWorkspaceRuns', revision, value => { clearTimeout(timer); resolve(value); });
        });
        try { return json ? JSON.parse(json) : null; } catch { return null; }
      },
      async readWorkspaceRunsQuestion(revision, itemId) {
        if (!Number.isSafeInteger(revision) || revision < 0 || revision > 0xffffffff ||
            typeof itemId !== 'string' || !/^[A-Za-z0-9._:-]{1,128}$/.test(itemId) ||
            itemId === '.' || itemId === '..') return null;
        const json = await new Promise(resolve => {
          const timer = setTimeout(() => resolve(''), 3000);
          invoke('readWorkspaceRunsQuestion', revision, itemId,
                 value => { clearTimeout(timer); resolve(value); });
        });
        try { return json ? JSON.parse(json) : null; } catch { return null; }
      },
      async readWorkspacePageMemory(revision) {
        if (!Number.isSafeInteger(revision) || revision < 0 || revision > 0xffffffff) return null;
        const json = await new Promise(resolve => {
          const timer = setTimeout(() => resolve(''), 8000);
          invoke('readWorkspacePageMemory', revision, value => { clearTimeout(timer); resolve(value); });
        });
        try { return json ? JSON.parse(json) : null; } catch { return null; }
      },
      async readWorkspaceEar(revision) {
        if (!Number.isSafeInteger(revision) || revision < 0 || revision > 0xffffffff) return null;
        const json = await new Promise(resolve => {
          const timer = setTimeout(() => resolve(''), 8000);
          invoke('readWorkspaceEar', revision, value => { clearTimeout(timer); resolve(value); });
        });
        try { return json ? JSON.parse(json) : null; } catch { return null; }
      },
      saveWorkspacePageNote(revision, lease, text, captureId) {
        if (!Number.isSafeInteger(revision) || revision < 0 || revision > 0xffffffff ||
            typeof lease !== 'string' || lease.length !== 32 ||
            typeof text !== 'string' || !text.length || text.length > 8000 ||
            typeof captureId !== 'string' || !/^[0-9a-f]{32}$/.test(captureId)) {
          return Promise.resolve(false);
        }
        return new Promise(resolve => {
          const timer = setTimeout(() => resolve(false), 8000);
          invoke('saveWorkspacePageNote', revision, lease, text, captureId,
                 value => { clearTimeout(timer); resolve(value === true); });
        });
      },
      validatePageContext(revision, lease) {
        if (!Number.isSafeInteger(revision) || revision < 0 || revision > 0xffffffff ||
            typeof lease !== 'string' || lease.length > 64) return Promise.resolve(false);
        return new Promise(resolve => {
          const timer = setTimeout(() => resolve(false), 2000);
          invoke('validatePageContext', revision, lease, value => { clearTimeout(timer); resolve(value === true); });
        });
      },
      openAppPath(revision, path) {
        if (Number.isSafeInteger(revision) && typeof path === 'string' &&
            path.length <= 4096) invoke('openAppPath', revision, path);
      },
      setEarLoudness(revision, loudness) {
        if (Number.isSafeInteger(revision)) {
          invoke('setEarLoudness', revision, loudness);
        }
      },
      pauseEar(revision) {
        if (Number.isSafeInteger(revision)) invoke('pauseEar', revision);
      },
      listenToTab(revision) {
        if (Number.isSafeInteger(revision)) invoke('listenToTab', revision);
      },
      setRunsAttention(revision, active) {
        if (Number.isSafeInteger(revision) && revision >= 0 &&
            revision <= 0xffffffff && typeof active === 'boolean') {
          invoke('setRunsAttention', revision, active);
        }
      },
      animateChipToSheet(revision, rect, opening) {
        if (!Number.isSafeInteger(revision) || revision < 0 ||
            revision > 0xffffffff || !rect || typeof rect !== 'object' ||
            !Number.isSafeInteger(opening) || opening <= 0) return;
        const coords = [rect.x, rect.y, rect.width, rect.height];
        if (!coords.every(Number.isSafeInteger) || rect.width <= 0 ||
            rect.height <= 0) return;
        const priorOpening = requestedSheetOpening || activeSheetOpening;
        if (priorOpening) cancelSheetOpening(priorOpening);
        requestedSheetOpening = opening;
        queuedFrameOpening = opening;
        watchSheetOpening(opening);
        invoke('animateChipToSheet', revision, ...coords, duration => {
          if (!Number.isSafeInteger(duration) || duration <= 0 ||
              opening !== requestedSheetOpening) {
            cancelSheetOpening(opening);
            return;
          }
          const animateSheet = (frames = 0) => {
            if (opening !== requestedSheetOpening) return;
            const sheet = document.getElementById('notifiers-dropdown');
            if (!sheet ||
                sheet.dataset.magicanOpening !== String(opening)) {
              if (frames < 20) {
                scheduleSheetFrame(opening,
                                   () => animateSheet(frames + 1));
              } else {
                cancelSheetOpening(opening);
              }
              return;
            }
            if (typeof sheet.animate !== 'function') {
              cancelSheetOpening(opening);
              return;
            }
            const target = sheet.getBoundingClientRect();
            if (target.width <= 0 || target.height <= 0) {
              cancelSheetOpening(opening);
              return;
            }
            const sx = rect.width / target.width;
            const sy = rect.height / target.height;
            const dx = rect.x - target.x;
            const dy = rect.y - target.y;
            const animation = sheet.animate([
              {
                transformOrigin: '0 0',
                transform: `translate(${dx}px, ${dy}px) scale(${sx}, ${sy})`,
              },
              {
                transformOrigin: '0 0',
                transform: 'translate(0, 0) scale(1, 1)',
              },
            ], { duration, easing: 'cubic-bezier(0.22, 1, 0.36, 1)' });
            activeSheetAnimation = animation;
            activeSheetOpening = opening;
            animation.onfinish = () =>
                completeSheetOpening(opening, animation);
            observedOpeningSeen = true;
          };
          scheduleSheetFrame(opening,
              () => scheduleSheetFrame(opening, () => animateSheet()));
        });
      },
      supportsSheetBackdrop: true,
      supportsSavedExcerptDraft: true,
      setHitRegions(revision, rects, sheetBackdrop = false) {
        if (!Number.isSafeInteger(revision) || !Array.isArray(rects) ||
            rects.length > 12) return;
        const coords = rects.flatMap(
            rect => [rect.x, rect.y, rect.width, rect.height]);
        if (coords.every(Number.isSafeInteger)) {
          invoke('setHitRegions', revision, coords, sheetBackdrop === true);
        }
      }
    }) });
    window.dispatchEvent(new Event('magican-notifiers-ready'));
    return true;
  }
)js";

}  // namespace

NotifiersBindings::NotifiersBindings(content::RenderFrame* frame)
    : RenderFrameObserver(frame) {}

NotifiersBindings::~NotifiersBindings() = default;

void NotifiersBindings::DidCreateScriptContext(v8::Local<v8::Context> context,
                                               int32_t world_id) {
  if (world_id != 0 || !render_frame()->IsMainFrame() ||
      !base::FeatureList::IsEnabled(chrome::features::kMagicanNotifiers)) {
    return;
  }
  const GURL url(render_frame()->GetWebFrame()->GetDocument().Url());
  if (!chrome::IsPackagedMagicanUiUrl(url) || url.path() != "/notifiers" ||
      url.has_query()) {
    return;
  }
  Reset();
  context_.Reset(v8::Isolate::GetCurrent(), context);
  Probe();
}

void NotifiersBindings::WillReleaseScriptContext(v8::Local<v8::Context> context,
                                                 int32_t world_id) {
  if (world_id == 0 && !context_.IsEmpty() &&
      context_.Get(v8::Isolate::GetCurrent()) == context) {
    Reset();
  }
}

void NotifiersBindings::DidFinishLoad() {
  if (!context_.IsEmpty() && !installed_) {
    Probe();
  }
}

void NotifiersBindings::OnDestruct() {
  delete this;
}

void NotifiersBindings::Reset() {
  weak_factory_.InvalidateWeakPtrs();
  listener_.Reset();
  geometry_revision_.reset();
  client_.reset();
  host_.reset();
  context_.Reset();
  installed_ = false;
}

void NotifiersBindings::Probe() {
  if (!host_.is_bound() || !host_.is_connected()) {
    host_.reset();
    render_frame()->GetBrowserInterfaceBroker().GetInterface(
        host_.BindNewPipeAndPassReceiver());
  }
  host_->Probe(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
      base::BindOnce(&NotifiersBindings::Install, weak_factory_.GetWeakPtr()),
      false));
}

void NotifiersBindings::Install(bool admitted) {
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
           isolate, base::BindRepeating(&NotifiersBindings::Invoke,
                                        weak_factory_.GetWeakPtr()))
           ->GetFunction(context)
           .ToLocal(&native) ||
      !v8::Script::Compile(context, gin::StringToV8(isolate, kInstall))
           .ToLocal(&script) ||
      !script->Run(context).ToLocal(&factory) || !factory->IsFunction()) {
    return;
  }
  v8::Local<v8::Value> args[] = {native};
  v8::Local<v8::Value> result;
  installed_ = factory.As<v8::Function>()
                   ->Call(context, v8::Undefined(isolate), 1, args)
                   .ToLocal(&result) &&
               result->IsTrue();
}

void NotifiersBindings::Invoke(gin::Arguments* args) {
  std::string method;
  if (!host_.is_bound() || !args->GetNext(&method)) {
    return;
  }
  if (method == "subscribe") {
    v8::Local<v8::Function> listener;
    if (args->GetNext(&listener)) {
      listener_.Reset(args->isolate(), listener);
      geometry_revision_.reset();
      client_.reset();
      host_->Subscribe(client_.BindNewPipeAndPassRemote());
    }
  } else if (method == "openReader") {
    uint32_t revision;
    if (args->GetNext(&revision)) {
      host_->OpenReader(revision);
    }
  } else if (method == "openPageInfo") {
    uint32_t revision;
    if (args->GetNext(&revision)) {
      host_->OpenPageInfo(revision);
    }
  } else if (method == "readPageContext") {
    uint32_t revision;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&callback)) {
      host_->ReadPageContext(
          revision, mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                        base::BindOnce(&NotifiersBindings::ResolvePageContext,
                                       weak_factory_.GetWeakPtr(),
                                       v8::Global<v8::Function>(args->isolate(),
                                                                callback)),
                        mojom::NotifiersPageContextPtr()));
    }
  } else if (method == "readWorkspaceRuns" ||
             method == "readWorkspacePageMemory" ||
             method == "readWorkspaceEar") {
    uint32_t revision;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&callback)) {
      auto reply = mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&NotifiersBindings::ResolveJson,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Function>(args->isolate(), callback)),
          std::string());
      if (method == "readWorkspaceRuns") {
        host_->ReadWorkspaceRuns(revision, std::move(reply));
      } else if (method == "readWorkspacePageMemory") {
        host_->ReadWorkspacePageMemory(revision, std::move(reply));
      } else {
        host_->ReadWorkspaceEar(revision, std::move(reply));
      }
    }
  } else if (method == "readWorkspaceRunsQuestion") {
    uint32_t revision;
    std::string item_id;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&item_id) &&
        args->GetNext(&callback)) {
      host_->ReadWorkspaceRunsQuestion(
          revision, item_id,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(
                  &NotifiersBindings::ResolveJson, weak_factory_.GetWeakPtr(),
                  v8::Global<v8::Function>(args->isolate(), callback)),
              std::string()));
    }
  } else if (method == "saveWorkspacePageNote") {
    uint32_t revision;
    std::string token;
    std::string text;
    std::string capture_id;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&token) &&
        args->GetNext(&text) && args->GetNext(&capture_id) &&
        args->GetNext(&callback)) {
      host_->SaveWorkspacePageNote(
          revision, token, text, capture_id,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(
                  &NotifiersBindings::ResolveBool, weak_factory_.GetWeakPtr(),
                  v8::Global<v8::Function>(args->isolate(), callback)),
              false));
    }
  } else if (method == "validatePageContext") {
    uint32_t revision;
    std::string token;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&token) &&
        args->GetNext(&callback)) {
      host_->ValidatePageContext(
          revision, token,
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(
                  &NotifiersBindings::ResolveBool, weak_factory_.GetWeakPtr(),
                  v8::Global<v8::Function>(args->isolate(), callback)),
              false));
    }
  } else if (method == "openAppPath") {
    uint32_t revision;
    std::string path;
    if (args->GetNext(&revision) && args->GetNext(&path)) {
      host_->OpenAppPath(revision, path);
    }
  } else if (method == "setEarLoudness") {
    uint32_t revision;
    std::string loudness;
    if (args->GetNext(&revision) && args->GetNext(&loudness)) {
      if (loudness == "quiet") {
        host_->SetEarLoudness(revision, mojom::NotifiersEarLoudness::kQuiet);
      } else if (loudness == "graded") {
        host_->SetEarLoudness(revision, mojom::NotifiersEarLoudness::kGraded);
      } else if (loudness == "bold") {
        host_->SetEarLoudness(revision, mojom::NotifiersEarLoudness::kBold);
      }
    }
  } else if (method == "pauseEar") {
    uint32_t revision;
    if (args->GetNext(&revision)) {
      host_->PauseEar(revision);
    }
  } else if (method == "listenToTab") {
    uint32_t revision;
    if (args->GetNext(&revision)) {
      host_->ListenToTab(revision);
    }
  } else if (method == "setRunsAttention") {
    uint32_t revision;
    bool active;
    if (args->GetNext(&revision) && args->GetNext(&active)) {
      host_->SetRunsAttention(revision, active);
    }
  } else if (method == "setHitRegions") {
    uint32_t revision;
    std::vector<int32_t> coordinates;
    bool sheet_backdrop;
    if (args->GetNext(&revision) && args->GetNext(&coordinates) &&
        args->GetNext(&sheet_backdrop)) {
      host_->SetHitRegions(revision, coordinates, sheet_backdrop);
    }
  } else if (method == "animateChipToSheet") {
    uint32_t revision;
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&revision) && args->GetNext(&x) && args->GetNext(&y) &&
        args->GetNext(&width) && args->GetNext(&height) && width > 0 &&
        height > 0 && args->GetNext(&callback)) {
      auto source = mojom::NotifiersSourceRect::New();
      source->x = x;
      source->y = y;
      source->width = width;
      source->height = height;
      host_->AnimateChipToSheet(
          revision, std::move(source),
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
              base::BindOnce(&NotifiersBindings::ResolveDuration,
                             weak_factory_.GetWeakPtr(),
                             v8::Global<v8::Function>(args->isolate(),
                                                      callback)),
              0));
    }
  }
}

void NotifiersBindings::ResolveDuration(v8::Global<v8::Function> reply,
                                        uint32_t duration_ms) {
  Call(reply, base::Value(static_cast<int>(duration_ms)));
}

void NotifiersBindings::ResolveJson(v8::Global<v8::Function> reply,
                                    const std::string& json) {
  Call(reply, base::Value(json));
}

void NotifiersBindings::OnGeometry(mojom::NotifiersGeometryPtr geometry) {
  if (listener_.IsEmpty() || context_.IsEmpty() || !geometry) {
    return;
  }
  base::DictValue state;
  state.Set("type", "geometry");
  geometry_revision_ = geometry->revision;
  state.Set("revision", static_cast<double>(geometry->revision));
  state.Set("width", geometry->width);
  state.Set("height", geometry->height);
  state.Set("maxDropdownHeight", geometry->max_dropdown_height);
  state.Set("presentation", geometry->presentation);
  state.Set("earListening", geometry->ear_listening);
  state.Set("profilePublishersAllowed", geometry->profile_publishers_allowed);
  state.Set("startupPeerExpected", geometry->startup_peer_expected);
  state.Set("workspaceEarAvailable", geometry->workspace_ear_available);
  state.Set("earAvailable", geometry->ear_available);
  if (geometry->current_run_id) {
    state.Set("currentRunId", *geometry->current_run_id);
  }
  switch (geometry->capture_state) {
    case mojom::NotifiersCaptureState::kStopped:
      state.Set("earCapture", "stopped");
      break;
    case mojom::NotifiersCaptureState::kRecording:
      state.Set("earCapture", "recording");
      break;
    case mojom::NotifiersCaptureState::kOwnTab:
      state.Set("earCapture", "own-tab");
      break;
    case mojom::NotifiersCaptureState::kPaused:
      state.Set("earCapture", "paused");
      break;
  }
  switch (geometry->ear_loudness) {
    case mojom::NotifiersEarLoudness::kQuiet:
      state.Set("earLoudness", "quiet");
      break;
    case mojom::NotifiersEarLoudness::kGraded:
      state.Set("earLoudness", "graded");
      break;
    case mojom::NotifiersEarLoudness::kBold:
      state.Set("earLoudness", "bold");
      break;
  }
  Emit(base::Value(std::move(state)));
}

void NotifiersBindings::OnExcerptSaved(const std::string& excerpt_id,
                                       int32_t source_tab,
                                       uint32_t revision,
                                       mojom::NotifiersExcerptOriginPtr origin,
                                       bool require_scoped_drop) {
  auto event = base::DictValue()
                   .Set("type", require_scoped_drop ? "excerptSaveReceipt"
                                                   : "excerptSaved")
                   .Set("excerptId", excerpt_id)
                   .Set("sourceTab", source_tab)
                   .Set("revision", static_cast<double>(revision));
  if (origin) {
    event.Set("sourceX", origin->x).Set("sourceY", origin->y);
  }
  Emit(base::Value(std::move(event)));
}

void NotifiersBindings::OnCommand(mojom::NotifiersCommand command,
                                  int32_t anchor_x,
                                  uint32_t revision,
                                  const std::string& pending_item_id) {
  base::DictValue event;
  event.Set("type", "command");
  switch (command) {
    case mojom::NotifiersCommand::kOpenThisPage:
      // The native Glance control opens only the page it addressed.
      if (geometry_revision_ != revision) {
        return;
      }
      event.Set("command", "openThisPage");
      event.Set("revision", static_cast<double>(revision));
      break;
    case mojom::NotifiersCommand::kOpenUrgent:
      event.Set("command", "openUrgent");
      break;
    case mojom::NotifiersCommand::kOpenEar:
      event.Set("command", "openEar");
      event.Set("revision", static_cast<double>(revision));
      break;
    case mojom::NotifiersCommand::kOpenRuns:
      event.Set("command", "openRuns");
      event.Set("revision", static_cast<double>(revision));
      break;
    case mojom::NotifiersCommand::kDismiss:
      event.Set("command", "dismiss");
      break;
    case mojom::NotifiersCommand::kOpenRunsItem:
      event.Set("command", "openRunsItem");
      event.Set("revision", static_cast<double>(revision));
      event.Set("pendingItemId", pending_item_id);
      break;
  }
  event.Set("anchorX", anchor_x);
  Emit(base::Value(std::move(event)));
}

void NotifiersBindings::Emit(base::Value event) {
  if (listener_.IsEmpty() || context_.IsEmpty()) {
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
  auto converter = content::V8ValueConverter::Create();
  v8::Local<v8::Value> value = converter->ToV8Value(event, context);
  std::ignore =
      listener_.Get(isolate)->Call(context, v8::Undefined(isolate), 1, &value);
}

void NotifiersBindings::ResolvePageContext(
    v8::Global<v8::Function> reply,
    mojom::NotifiersPageContextPtr page) {
  if (!page) {
    Call(reply, base::Value());
    return;
  }
  auto value = base::DictValue()
                   .Set("revision", static_cast<double>(page->revision))
                   .Set("lease", page->lease)
                   .Set("url", page->url)
                   .Set("canonicalUrl", page->canonical_url)
                   .Set("ogUrl", page->og_url);
  Call(reply, base::Value(std::move(value)));
}

void NotifiersBindings::ResolveBool(v8::Global<v8::Function> reply,
                                    bool value) {
  Call(reply, base::Value(value));
}

void NotifiersBindings::Call(v8::Global<v8::Function>& reply,
                             base::Value value) {
  if (reply.IsEmpty() || context_.IsEmpty()) {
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
  auto converter = content::V8ValueConverter::Create();
  v8::Local<v8::Value> result = converter->ToV8Value(value, context);
  std::ignore =
      reply.Get(isolate)->Call(context, v8::Undefined(isolate), 1, &result);
}

}  // namespace magican
