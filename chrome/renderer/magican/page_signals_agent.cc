// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican/page_signals_agent.h"

#include <memory>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>

#include "base/functional/bind.h"
#include "base/notreached.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/values.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "content/public/renderer/render_frame.h"
#include "content/public/renderer/v8_value_converter.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_registry.h"
#include "third_party/blink/public/platform/web_isolated_world_info.h"
#include "third_party/blink/public/platform/web_security_origin.h"
#include "third_party/blink/public/platform/web_string.h"
#include "third_party/blink/public/web/web_local_frame.h"
#include "third_party/blink/public/web/web_script_source.h"
#include "url/gurl.h"
#include "url/origin.h"
#include "v8/include/v8-context.h"
#include "v8/include/v8-function-callback.h"
#include "v8/include/v8-function.h"
#include "v8/include/v8-isolate.h"
#include "v8/include/v8-local-handle.h"
#include "v8/include/v8-object.h"
#include "v8/include/v8-maybe.h"
#include "v8/include/v8-primitive.h"
#include "v8/include/v8-value.h"

namespace magican {

namespace {

// Each script ran at document_idle as a content script; here it runs at
// DOMContentLoaded, or at once when that has passed (a late Start, or a
// prerendered page that was activated).
constexpr char kRunWhenReadyPrefix[] =
    "(function () {\n"
    "  const run = () => {\n";
constexpr char kRunWhenReadySuffix[] =
    "\n  };\n"
    "  if (document.readyState === 'loading') {\n"
    "    document.addEventListener('DOMContentLoaded', run, { once: true });\n"
    "  } else {\n"
    "    run();\n"
    "  }\n"
    "})();\n";

std::string_view ApplyVerb(mojom::WhatsAppApply decision) {
  switch (decision) {
    case mojom::WhatsAppApply::kJoin:
      return "join";
    case mojom::WhatsAppApply::kListen:
      return "listen";
    case mojom::WhatsAppApply::kIgnore:
      return "ignore";
    case mojom::WhatsAppApply::kCancel:
      return "cancel";
    case mojom::WhatsAppApply::kLeave:
      return "leave";
  }
  NOTREACHED();
}

// Fixed verb literals and a positive integer formatted here: no string from
// the browser or the page is spliced into script.
std::string ApplyCall(mojom::WhatsAppApply decision, int32_t occurrence) {
  return base::StrCat({"globalThis.magicanWhatsAppApply?.('",
                       ApplyVerb(decision), "', ",
                       base::NumberToString(occurrence), ");"});
}

constexpr char kRestartCall[] = "globalThis.magicanWhatsAppRestart?.();";

// The first argument as a dictionary, or nullopt.
std::optional<base::DictValue> DictArgument(
    const v8::FunctionCallbackInfo<v8::Value>& args) {
  if (args.Length() < 1 || !args[0]->IsObject()) {
    return std::nullopt;
  }
  v8::Isolate* isolate = args.GetIsolate();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  std::unique_ptr<base::Value> value =
      content::V8ValueConverter::Create()->FromV8Value(args[0], context);
  if (!value || !value->is_dict()) {
    return std::nullopt;
  }
  return std::move(*value).TakeDict();
}

bool AddFunction(v8::Local<v8::Context> context,
                 v8::Local<v8::Object> target,
                 const char* name,
                 v8::FunctionCallback callback) {
  v8::Isolate* isolate = v8::Isolate::GetCurrent();
  v8::Local<v8::Function> function;
  if (!v8::Function::New(context, callback).ToLocal(&function)) {
    return false;
  }
  return target
      ->CreateDataProperty(context,
                           v8::String::NewFromUtf8(isolate, name)
                               .ToLocalChecked(),
                           function)
      .FromMaybe(false);
}

}  // namespace

// static
void PageSignalsAgent::MaybeCreate(
    content::RenderFrame* frame,
    blink::AssociatedInterfaceRegistry* registry) {
  if (frame->IsMainFrame()) {
    // Deletes itself in OnDestruct().
    new PageSignalsAgent(frame, registry);
  }
}

PageSignalsAgent::PageSignalsAgent(content::RenderFrame* frame,
                                   blink::AssociatedInterfaceRegistry* registry)
    : content::RenderFrameObserver(frame),
      content::RenderFrameObserverTracker<PageSignalsAgent>(frame) {
  registry->AddInterface<mojom::PageSignalsAgent>(base::BindRepeating(
      &PageSignalsAgent::Bind, weak_factory_.GetWeakPtr()));
}

PageSignalsAgent::~PageSignalsAgent() = default;

void PageSignalsAgent::Bind(
    mojo::PendingAssociatedReceiver<mojom::PageSignalsAgent> receiver) {
  receiver_.reset();
  receiver_.Bind(std::move(receiver));
  // The browser drops the binding when the document stops being the
  // primary page; the scripts keep running, but report to nobody.
  receiver_.reset_on_disconnect();
}

void PageSignalsAgent::ResetBindings() {
  receiver_.reset();
  host_.reset();
}

void PageSignalsAgent::OnDestruct() {
  delete this;
}

void PageSignalsAgent::DidCreateNewDocument() {
  // A new document starts with no scripts and no host.
  ResetBindings();
  started_ = false;
  whatsapp_started_ = false;
  whatsapp_ready_ = false;
}

void PageSignalsAgent::DidCreateScriptContext(v8::Local<v8::Context> context,
                                              int32_t world_id) {
  if (world_id != ISOLATED_WORLD_ID_MAGICAN_PAGE_SIGNALS) {
    return;
  }
  v8::Isolate* isolate = v8::Isolate::GetCurrent();
  v8::HandleScope handle_scope(isolate);
  v8::Context::Scope context_scope(context);
  v8::Local<v8::Object> bindings = v8::Object::New(isolate);
  if (!AddFunction(context, bindings, "ambientSignal",
                   &PageSignalsAgent::AmbientSignalFromScript) ||
      !AddFunction(context, bindings, "whatsappRing",
                   &PageSignalsAgent::WhatsAppRingFromScript) ||
      !AddFunction(context, bindings, "whatsappIgnore",
                   &PageSignalsAgent::WhatsAppIgnoreFromScript) ||
      !AddFunction(context, bindings, "whatsappReady",
                   &PageSignalsAgent::WhatsAppReadyFromScript)) {
    return;
  }
  // Only this world's global gets it: page scripts and other worlds never
  // see the object.
  std::ignore = context->Global()->CreateDataProperty(
      context, v8::String::NewFromUtf8Literal(isolate, "magican"), bindings);
}

void PageSignalsAgent::RunInWorld(std::string_view script) {
  render_frame()->GetWebFrame()->ExecuteScriptInIsolatedWorld(
      ISOLATED_WORLD_ID_MAGICAN_PAGE_SIGNALS,
      blink::WebScriptSource(blink::WebString::FromUtf8(script)),
      blink::BackForwardCacheAware::kAllow);
}

void PageSignalsAgent::Start(
    bool ambient,
    bool whatsapp,
    const std::string& ambient_js,
    const std::string& whatsapp_js,
    mojo::PendingAssociatedRemote<mojom::PageSignalsHost> host) {
  host_.reset();
  host_.Bind(std::move(host));
  host_.reset_on_disconnect();
  if (started_) {
    // A back/forward cache restore: the new host keeps decisions until it
    // hears the page is ready, and the script will not say so again. The
    // new host has no token for the call the script holds, so the watcher
    // starts over and reports what is up as a new call.
    if (whatsapp && whatsapp_ready_) {
      host_->WhatsAppReady();
    }
    if (whatsapp && whatsapp_started_) {
      RunInWorld(kRestartCall);
    }
    return;
  }
  started_ = true;

  blink::WebIsolatedWorldInfo info;
  info.human_readable_name =
      blink::WebString::FromUtf8(kMagicanPageSignalsWorldName);
  info.stable_id = blink::WebString::FromUtf8(kMagicanPageSignalsWorldName);
  info.security_origin = blink::WebSecurityOrigin(
      url::Origin::Create(GURL(kMagicanPageSignalsWorldOrigin)));
  blink::SetIsolatedWorldInfo(ISOLATED_WORLD_ID_MAGICAN_PAGE_SIGNALS, info);

  if (ambient && !ambient_js.empty()) {
    RunInWorld(base::StrCat({kRunWhenReadyPrefix, ambient_js,
                             kRunWhenReadySuffix}));
  }
  if (whatsapp && !whatsapp_js.empty()) {
    whatsapp_started_ = true;
    RunInWorld(base::StrCat({kRunWhenReadyPrefix, whatsapp_js,
                             kRunWhenReadySuffix}));
  }
}

void PageSignalsAgent::ApplyWhatsApp(mojom::WhatsAppApply decision,
                                     int32_t occurrence) {
  // The browser sends decisions only after WhatsAppReady, and only for a
  // call the page reported (its occurrences count from 1).
  if (!whatsapp_ready_ || occurrence < 1) {
    return;
  }
  RunInWorld(ApplyCall(decision, occurrence));
}

void PageSignalsAgent::RestartWhatsApp() {
  if (whatsapp_started_) {
    RunInWorld(kRestartCall);
  }
}

// static
PageSignalsAgent* PageSignalsAgent::FromCallback(
    const v8::FunctionCallbackInfo<v8::Value>& args) {
  v8::Local<v8::Context> context = args.GetIsolate()->GetCurrentContext();
  blink::WebLocalFrame* frame = blink::WebLocalFrame::FrameForContext(context);
  if (!frame) {
    return nullptr;
  }
  content::RenderFrame* render_frame =
      content::RenderFrame::FromWebFrame(frame);
  return render_frame ? PageSignalsAgent::Get(render_frame) : nullptr;
}

// static
void PageSignalsAgent::AmbientSignalFromScript(
    const v8::FunctionCallbackInfo<v8::Value>& args) {
  PageSignalsAgent* agent = FromCallback(args);
  if (!agent || !agent->host_.is_bound()) {
    return;
  }
  if (std::optional<base::DictValue> signal = DictArgument(args)) {
    agent->host_->AmbientSignal(std::move(*signal));
  }
}

// static
void PageSignalsAgent::WhatsAppRingFromScript(
    const v8::FunctionCallbackInfo<v8::Value>& args) {
  PageSignalsAgent* agent = FromCallback(args);
  if (!agent || !agent->host_.is_bound()) {
    return;
  }
  if (std::optional<base::DictValue> ring = DictArgument(args)) {
    agent->host_->WhatsAppRing(std::move(*ring));
  }
}

// static
void PageSignalsAgent::WhatsAppIgnoreFromScript(
    const v8::FunctionCallbackInfo<v8::Value>& args) {
  PageSignalsAgent* agent = FromCallback(args);
  if (!agent || !agent->host_.is_bound() || args.Length() < 1 ||
      !args[0]->IsInt32()) {
    return;
  }
  const int32_t occurrence = args[0].As<v8::Int32>()->Value();
  if (occurrence >= 1) {
    agent->host_->WhatsAppIgnore(occurrence);
  }
}

// static
void PageSignalsAgent::WhatsAppReadyFromScript(
    const v8::FunctionCallbackInfo<v8::Value>& args) {
  PageSignalsAgent* agent = FromCallback(args);
  if (!agent || !agent->whatsapp_started_) {
    return;
  }
  agent->whatsapp_ready_ = true;
  if (agent->host_.is_bound()) {
    agent->host_->WhatsAppReady();
  }
}

}  // namespace magican
