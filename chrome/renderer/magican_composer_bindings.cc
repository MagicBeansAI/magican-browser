// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican_composer_bindings.h"

#include <array>
#include <tuple>
#include <utility>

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
#include "url/gurl.h"
#include "v8/include/v8-microtask-queue.h"
#include "v8/include/v8.h"

namespace magican {
namespace {

constexpr char kInstall[] = R"js(
  (invoke, panel) => {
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
      navigate(text) {
        if (typeof text === 'string') invoke('navigate', text);
      },
      back() { invoke('back'); },
      forward() { invoke('forward'); },
      reload() { invoke('reload'); },
      stop() { invoke('stop'); },
      focusPage() { invoke('focusPage'); },
      showPageInfo() { invoke('showPageInfo'); },
      activateSuggestion(url) {
        if (typeof url === 'string') invoke('activateSuggestion', url);
      },
      setDockAtTop(top) {
        if (typeof top === 'boolean') invoke('setDockAtTop', top);
      },
      suggest(text) {
        if (typeof text !== 'string') return Promise.resolve([]);
        return new Promise(resolve => invoke('suggest', text, resolve));
      },
      reportExpanded(expanded) {
        if (panel && typeof expanded === 'boolean') {
          invoke('reportExpanded', expanded);
        }
      },
      reportHeight(height) {
        if (Number.isFinite(height) && height >= 0 && height < 32768) {
          invoke('reportHeight', Math.ceil(height));
        }
      },
    }) });
    window.dispatchEvent(new Event('magican-composer-ready'));
    return true;
  }
)js";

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
  value.Set("loading", state->loading);
  value.Set("dockAtTop", state->dock_at_top);
  if (state->context_token) {
    value.Set("contextToken", *state->context_token);
  }
  return base::Value(std::move(value));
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
  v8::Local<v8::Value> args[] = {native, v8::Boolean::New(isolate, panel)};
  v8::Local<v8::Value> result;
  installed_ = factory.As<v8::Function>()
                   ->Call(context, v8::Undefined(isolate), 2, args)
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
  } else if (method == "suggest") {
    std::string text;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&text) && args->GetNext(&callback)) {
      host_->Suggest(
          text, mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                    base::BindOnce(&ComposerBindings::ResolveSuggestions,
                                   weak_factory_.GetWeakPtr(),
                                   v8::Global<v8::Function>(isolate, callback)),
                    std::vector<mojom::ComposerSuggestionPtr>()));
    }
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
  } else if (method == "reportExpanded") {
    bool expanded;
    if (args->GetNext(&expanded)) {
      host_->ReportPanelExpanded(expanded);
    }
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
  } else if (method == "showPageInfo") {
    host_->ShowPageInfo();
  } else if (method == "activateSuggestion") {
    std::string url;
    if (args->GetNext(&url)) {
      host_->ActivateSuggestion(url);
    }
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

void ComposerBindings::ResolveState(v8::Global<v8::Function> reply,
                                    mojom::ComposerTabStatePtr state) {
  Call(reply, {}, TabState(std::move(state)));
}

void ComposerBindings::ResolveSuggestions(
    v8::Global<v8::Function> reply,
    std::vector<mojom::ComposerSuggestionPtr> matches) {
  base::ListValue result;
  for (const auto& match : matches) {
    result.Append(
        base::DictValue()
            .Set("kind", match->kind)
            .Set("title", match->title)
            .Set("url", match->url)
            .Set("hint", match->hint)
            .Set("fillIntoEdit", match->fill_into_edit)
            .Set("inlineAutocompletion", match->inline_autocompletion));
  }
  Call(reply, {}, base::Value(std::move(result)));
}

void ComposerBindings::OnTabState(mojom::ComposerTabStatePtr state) {
  Call(listener_, "tabState", TabState(std::move(state)));
}

void ComposerBindings::OnSelection(const std::optional<std::string>& text) {
  Call(listener_, "selection", text ? base::Value(*text) : base::Value());
}

void ComposerBindings::OnFocusRequest(mojom::ComposerFocusReason reason) {
  Call(listener_, "focusRequest", base::Value(FocusName(reason)));
}

}  // namespace magican
