// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican_thread_bindings.h"

#include <string>
#include <string_view>
#include <utility>

#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "chrome/common/magican_features.h"
#include "chrome/renderer/magican_thread_admission.h"
#include "content/public/renderer/render_frame.h"
#include "gin/arguments.h"
#include "gin/converter.h"
#include "gin/dictionary.h"
#include "gin/function_template.h"
#include "mojo/public/cpp/bindings/callback_helpers.h"
#include "third_party/blink/public/platform/browser_interface_broker_proxy.h"
#include "third_party/blink/public/platform/scheduler/web_agent_group_scheduler.h"
#include "third_party/blink/public/web/web_document.h"
#include "third_party/blink/public/web/web_local_frame.h"
#include "url/gurl.h"
#include "v8/include/v8-microtask-queue.h"

namespace magican {
namespace {

constexpr char kInstallBridge[] = R"js(
  (getBinding, takeThreadAction, reportThreadPurpose) => {
    const root = window.magican ?? {};
    if (window.magican == null) {
      Object.defineProperty(window, 'magican', {value: root});
    }
    const listeners = new Set();
    Object.defineProperty(root, 'browser', {value: Object.freeze({
      getBinding,
      takeThreadAction() { return takeThreadAction(false); },
      claimAskPurpose() { return takeThreadAction(true); },
      reportThreadPurpose,
      onBindingChanged(callback) {
        if (typeof callback !== 'function') {
          throw new TypeError('Expected a binding callback');
        }
        listeners.add(callback);
        return () => listeners.delete(callback);
      },
    })});
    return snapshot => {
      for (const listener of [...listeners]) {
        if (listeners.has(listener)) {
          try {
            listener(snapshot);
          } catch (error) {
            if (typeof reportError === 'function') reportError(error);
          }
        }
      }
    };
  }
)js";

std::string_view PurposeKind(chrome::mojom::ThreadTabPurposeKind kind) {
  switch (kind) {
    case chrome::mojom::ThreadTabPurposeKind::kThread:
      return "thread";
    case chrome::mojom::ThreadTabPurposeKind::kTask:
      return "task";
    case chrome::mojom::ThreadTabPurposeKind::kLesson:
      return "lesson";
    case chrome::mojom::ThreadTabPurposeKind::kLoose:
      return "loose";
  }
  return "loose";
}

v8::Local<v8::Value> ToScriptValue(
    v8::Isolate* isolate,
    const chrome::mojom::ThreadBindingSnapshotPtr& snapshot) {
  if (!snapshot) {
    return v8::Null(isolate);
  }
  auto value = gin::Dictionary::CreateEmpty(isolate);
  value.Set("url", snapshot->url);
  value.Set("windowTitle", snapshot->window_title);
  value.Set("tabId", snapshot->tab_id);
  value.Set("hasSelection", snapshot->context_text.has_value());
  value.Set("selectedTextLength", snapshot->selected_text_length);
  if (snapshot->context_text) {
    value.Set("contextText", *snapshot->context_text);
  }
  if (snapshot->frame_url) {
    value.Set("frameUrl", *snapshot->frame_url);
  }
  if (snapshot->purpose) {
    auto purpose = gin::Dictionary::CreateEmpty(isolate);
    purpose.Set("kind", PurposeKind(snapshot->purpose->kind));
    if (snapshot->purpose->id) {
      purpose.Set("id", *snapshot->purpose->id);
    } else {
      purpose.Set("id", v8::Local<v8::Value>(v8::Null(isolate)));
    }
    value.Set("purpose", gin::ConvertToV8(isolate, purpose));
  } else {
    value.Set("purpose", v8::Local<v8::Value>(v8::Null(isolate)));
  }
  return gin::ConvertToV8(isolate, value);
}

}  // namespace

ThreadBindings::ThreadBindings(content::RenderFrame* frame)
    : RenderFrameObserver(frame) {}

ThreadBindings::~ThreadBindings() = default;

void ThreadBindings::DidCreateScriptContext(v8::Local<v8::Context> context,
                                            int32_t world_id) {
  if (world_id != 0 || !render_frame()->IsMainFrame() ||
      !base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3)) {
    return;
  }
  const GURL url(render_frame()->GetWebFrame()->GetDocument().Url());
  if (!IsAdmittedThreadDocument(url)) {
    return;
  }
  Reset();
  context_.Reset(v8::Isolate::GetCurrent(), context);
  TryObserve();
}

void ThreadBindings::DidFinishLoad() {
  if (!context_.IsEmpty() && publisher_.IsEmpty()) {
    if (observing_) {
      retry_after_observe_ = true;
    } else {
      TryObserve();
    }
  }
}

void ThreadBindings::WillReleaseScriptContext(v8::Local<v8::Context> context,
                                              int32_t world_id) {
  if (world_id == 0 && !context_.IsEmpty() &&
      context_.Get(v8::Isolate::GetCurrent()) == context) {
    Reset();
  }
}

void ThreadBindings::OnDestruct() {
  delete this;
}

void ThreadBindings::Reset() {
  weak_factory_.InvalidateWeakPtrs();
  remote_.reset();
  receiver_.reset();
  publisher_.Reset();
  context_.Reset();
  current_.reset();
  observing_ = false;
  retry_after_observe_ = false;
}

void ThreadBindings::TryObserve() {
  observing_ = true;
  remote_.reset();
  receiver_.reset();
  render_frame()->GetBrowserInterfaceBroker().GetInterface(
      remote_.BindNewPipeAndPassReceiver());
  remote_->Observe(receiver_.BindNewPipeAndPassRemote(),
                   mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                       base::BindOnce(&ThreadBindings::OnInitial,
                                      weak_factory_.GetWeakPtr()),
                       chrome::mojom::ThreadBindingUpdatePtr()));
}

void ThreadBindings::OnInitial(chrome::mojom::ThreadBindingUpdatePtr update) {
  observing_ = false;
  if (!update) {
    if (std::exchange(retry_after_observe_, false)) {
      TryObserve();
    }
    return;
  }
  remote_.set_disconnect_handler(base::BindOnce(&ThreadBindings::OnDisconnected,
                                                weak_factory_.GetWeakPtr()));
  if (!current_ || update->revision >= current_->revision) {
    current_ = std::move(update);
  }

  v8::Isolate* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  const auto context = context_.Get(isolate);
  if (context.IsEmpty()) {
    return;
  }
  // Mojo delivers this outside V8. Blink's scoped microtask policy rejects
  // Script::Run unless a MicrotasksScope is already active.
  v8::MicrotasksScope microtasks_scope(
      context, v8::MicrotasksScope::kDoNotRunMicrotasks);
  v8::Context::Scope entered(context);
  v8::TryCatch try_catch(isolate);
  v8::Local<v8::Function> get_binding;
  if (!gin::CreateFunctionTemplate(
           isolate, base::BindRepeating(&ThreadBindings::GetBinding,
                                        weak_factory_.GetWeakPtr()))
           ->GetFunction(context)
           .ToLocal(&get_binding)) {
    return;
  }
  v8::Local<v8::Function> take_action;
  if (!gin::CreateFunctionTemplate(
           isolate, base::BindRepeating(&ThreadBindings::TakeThreadAction,
                                        weak_factory_.GetWeakPtr()))
           ->GetFunction(context)
           .ToLocal(&take_action)) {
    return;
  }
  v8::Local<v8::Function> report_purpose;
  if (!gin::CreateFunctionTemplate(
           isolate, base::BindRepeating(&ThreadBindings::ReportThreadPurpose,
                                        weak_factory_.GetWeakPtr()))
           ->GetFunction(context)
           .ToLocal(&report_purpose)) {
    return;
  }
  v8::Local<v8::Script> script;
  v8::Local<v8::Value> factory;
  v8::Local<v8::Value> publisher;
  v8::Local<v8::Value> arguments[] = {get_binding, take_action, report_purpose};
  if (!v8::Script::Compile(context, gin::StringToV8(isolate, kInstallBridge))
           .ToLocal(&script) ||
      !script->Run(context).ToLocal(&factory) || !factory->IsFunction() ||
      !factory.As<v8::Function>()
           ->Call(context, v8::Undefined(isolate), 3, arguments)
           .ToLocal(&publisher) ||
      !publisher->IsFunction()) {
    return;
  }
  publisher_.Reset(isolate, publisher.As<v8::Function>());
  render_frame()->ExecuteJavaScript(
      u"window.dispatchEvent(new Event('magicanbindingready'));");
}

void ThreadBindings::OnBindingChanged(
    chrome::mojom::ThreadBindingUpdatePtr update) {
  if (!current_ || update->revision > current_->revision) {
    const bool changed = !current_ || current_->snapshot != update->snapshot;
    current_ = std::move(update);
    if (changed) {
      Publish();
    }
    if (current_->has_pending_action && !publisher_.IsEmpty()) {
      render_frame()->ExecuteJavaScript(
          u"window.dispatchEvent(new Event('magicanthreadaction'));");
    }
  }
}

void ThreadBindings::OnDisconnected() {
  receiver_.reset();
  const bool had_snapshot = current_ && current_->snapshot;
  current_.reset();
  if (had_snapshot) {
    Publish();
  }
}

void ThreadBindings::GetBinding(gin::Arguments* args) {
  auto* isolate = args->isolate();
  const auto context = isolate->GetCurrentContext();
  if (context_.IsEmpty() || context_.Get(isolate) != context) {
    return;
  }
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return;
  }
  args->Return(resolver->GetPromise());
  v8::Global<v8::Promise::Resolver> pending(isolate, resolver);
  if (!remote_.is_connected()) {
    Reply(std::move(pending), nullptr);
    return;
  }
  remote_->GetBinding(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
      base::BindOnce(&ThreadBindings::Reply, weak_factory_.GetWeakPtr(),
                     std::move(pending)),
      chrome::mojom::ThreadBindingUpdatePtr()));
}

void ThreadBindings::TakeThreadAction(gin::Arguments* args) {
  bool claim_ask = false;
  if (!args->GetNext(&claim_ask)) {
    return;
  }
  auto* isolate = args->isolate();
  const auto context = isolate->GetCurrentContext();
  if (context_.IsEmpty() || context_.Get(isolate) != context) {
    return;
  }
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return;
  }
  args->Return(resolver->GetPromise());
  v8::Global<v8::Promise::Resolver> pending(isolate, resolver);
  if (!remote_.is_connected()) {
    ReplyWithAction(std::move(pending), nullptr);
    return;
  }
  remote_->TakeThreadAction(
      claim_ask,
      mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&ThreadBindings::ReplyWithAction,
                         weak_factory_.GetWeakPtr(), std::move(pending)),
          chrome::mojom::ThreadActionPtr()));
}

void ThreadBindings::ReportThreadPurpose(gin::Arguments* args) {
  auto* isolate = args->isolate();
  if (context_.IsEmpty() ||
      context_.Get(isolate) != isolate->GetCurrentContext() ||
      !remote_.is_connected()) {
    return;
  }
  std::string generation;
  std::string purpose_id;
  std::string principal;
  std::string workspace;
  bool live = false;
  if (args->GetNext(&generation) && args->GetNext(&purpose_id) &&
      args->GetNext(&principal) && args->GetNext(&workspace) &&
      args->GetNext(&live)) {
    remote_->ReportThreadPurpose(generation, purpose_id, principal, workspace,
                                 live);
  }
}

void ThreadBindings::ReplyWithAction(v8::Global<v8::Promise::Resolver> resolver,
                                     chrome::mojom::ThreadActionPtr action) {
  if (context_.IsEmpty()) {
    return;
  }
  v8::Isolate* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  const auto context = context_.Get(isolate);
  // Resolving the page promise queues a reaction. Run it before returning.
  v8::MicrotasksScope microtasks_scope(context,
                                       v8::MicrotasksScope::kRunMicrotasks);
  v8::Context::Scope entered(context);
  if (!action) {
    (void)resolver.Get(isolate)->Resolve(context, v8::Null(isolate));
    return;
  }
  auto value = gin::Dictionary::CreateEmpty(isolate);
  value.Set("generation", action->generation);
  std::string_view verb;
  switch (action->kind) {
    case chrome::mojom::ThreadActionKind::kDo:
      verb = "do";
      break;
    case chrome::mojom::ThreadActionKind::kTeach:
      verb = "teach";
      break;
    case chrome::mojom::ThreadActionKind::kThread:
      verb = "thread";
      break;
  }
  value.Set("verb", verb);
  value.Set("prompt", action->prompt);
  value.Set("binding", ToScriptValue(isolate, action->binding));
  (void)resolver.Get(isolate)->Resolve(context,
                                       gin::ConvertToV8(isolate, value));
}

void ThreadBindings::Reply(v8::Global<v8::Promise::Resolver> resolver,
                           chrome::mojom::ThreadBindingUpdatePtr update) {
  if (context_.IsEmpty()) {
    return;
  }
  v8::Isolate* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  const auto context = context_.Get(isolate);
  v8::MicrotasksScope microtasks_scope(context,
                                       v8::MicrotasksScope::kRunMicrotasks);
  v8::Context::Scope entered(context);
  if (!update) {
    (void)resolver.Get(isolate)->Resolve(context, v8::Null(isolate));
    return;
  }
  const auto& latest =
      current_ && current_->revision > update->revision ? current_ : update;
  (void)resolver.Get(isolate)->Resolve(
      context, ToScriptValue(isolate, latest->snapshot));
}

void ThreadBindings::Publish() {
  if (publisher_.IsEmpty()) {
    return;
  }
  if (context_.IsEmpty()) {
    return;
  }
  v8::Isolate* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  const auto context = context_.Get(isolate);
  v8::MicrotasksScope microtasks_scope(context,
                                       v8::MicrotasksScope::kRunMicrotasks);
  v8::Context::Scope entered(context);
  v8::TryCatch try_catch(isolate);
  v8::Local<v8::Value> argument =
      current_ ? ToScriptValue(isolate, current_->snapshot)
               : v8::Local<v8::Value>(v8::Null(isolate));
  (void)publisher_.Get(isolate)->Call(context, v8::Undefined(isolate), 1,
                                      &argument);
}

}  // namespace magican
