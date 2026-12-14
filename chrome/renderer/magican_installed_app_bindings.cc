// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican_installed_app_bindings.h"

#include <stdint.h>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "content/public/common/url_constants.h"
#include "content/public/renderer/render_frame.h"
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

// This code runs only in the browser's generated host document. The source
// app runs in a separate opaque frame and never sees the closure or Mojo.
constexpr char kMount[] = R"js(
  (native, entry) => {
    const status = document.getElementById('status');
    if (!status) { native('close'); return; }
    status.textContent = 'Opening installed app…';
    const frame = document.createElement('iframe');
    frame.title = 'Installed app';
    frame.setAttribute('sandbox', 'allow-scripts');
    frame.referrerPolicy = 'no-referrer';
    frame.width = '100%';
    const size = () => { frame.height = Math.max(innerHeight - 32, 260); };
    size();
    window.addEventListener('resize', size);

    let dead = false;
    let loaded = false;
    let sequence = 0;
    let tail = Promise.resolve();
    let promptDialog;
    let promptPending = false;
    const channel = 'magician-surface-bridge';
    const close = () => {
      if (dead) return;
      dead = true;
      promptDialog?.close();
      frame.remove();
      status.hidden = false;
      status.textContent = 'This installed app was closed. Reload to try again.';
      native('close');
    };
    const respond = (id, result) => {
      if (!dead) {
        frame.contentWindow?.postMessage(
          { channel, kind: 'reply', request_id: id, ...result }, '*');
      }
    };
    const offerPrompt = (id, value, assistant) => {
      const finish = (opened, reason) => {
        promptPending = false;
        respond(id, { result: { opened, ...(reason ? { reason } : {}) } });
      };
      if (promptPending) {
        respond(id, { result: { opened: false, reason: 'link_prompt_open' } });
        return;
      }
      const refused = assistant ? 'draft_invalid' : 'link_not_granted';
      if (typeof value !== 'string' || value.length > (assistant ? 4000 : 8192)) {
        finish(false, refused);
        return;
      }
      promptPending = true;
      native(assistant ? 'checkAssistant' : 'checkLink', value, admitted => {
        if (dead) return;
        if (!admitted) {
          finish(false, refused);
          return;
        }
        confirmPrompt(admitted, assistant, finish);
      });
    };
    const confirmPrompt = (value, assistant, finish) => {
      const dialog = document.createElement('dialog');
      const heading = document.createElement('h2');
      heading.id = 'installed-app-confirm-action';
      heading.textContent = assistant ? 'Ask your assistant?' : 'Open this link?';
      dialog.setAttribute('aria-labelledby', heading.id);
      const target = document.createElement('p');
      target.textContent = value;
      target.style.overflowWrap = 'anywhere';
      target.style.whiteSpace = 'pre-wrap';
      const cancel = document.createElement('button');
      cancel.textContent = 'Cancel';
      const open = document.createElement('button');
      open.textContent = assistant ? 'Open chat' : 'Open link';
      dialog.append(heading);
      if (assistant) {
        const note = document.createElement('p');
        note.textContent = 'Open this as a draft. It waits for you to send it.';
        dialog.append(note);
      }
      dialog.append(target, cancel, open);
      document.body.append(dialog);
      promptDialog = dialog;
      let opening = false;
      open.addEventListener('click', event => {
        if (!event.isTrusted || opening || dead) return;
        opening = true;
        dialog.close();
        native(assistant ? 'openAssistant' : 'openLink', value,
               opened => finish(!!opened));
      });
      cancel.addEventListener('click', () => dialog.close());
      dialog.addEventListener('close', () => {
        dialog.remove();
        if (promptDialog === dialog) promptDialog = undefined;
        if (!opening) finish(false);
        if (!dead) frame.focus();
      }, { once: true });
      dialog.showModal();
      cancel.focus();
    };
    window.addEventListener('message', event => {
      if (dead || event.source !== frame.contentWindow || event.origin !== 'null' ||
          event.data?.channel !== channel) return;
      const request = event.data.request;
      const id = request?.request_id;
      if (typeof id !== 'string' || !id || id.length > 256) return;
      if (request.method === 'open_link' || request.method === 'ask_assistant') {
        if (!/^[a-zA-Z0-9:._-]+$/.test(id)) return;
        const assistant = request.method === 'ask_assistant';
        offerPrompt(id, assistant ? request.payload?.draft : request.payload?.url,
                    assistant);
        return;
      }
      if (typeof request.method !== 'string' || request.sequence !== sequence + 1 ||
          sequence >= 32 || !request.payload || typeof request.payload !== 'object' ||
          Array.isArray(request.payload)) {
        close();
        return;
      }
      let payload;
      try { payload = JSON.stringify(request.payload); }
      catch { close(); return; }
      if (payload.length > 262144) { close(); return; }
      const number = ++sequence;
      const target = typeof request.view_or_action === 'string' ? request.view_or_action : '';
      tail = tail.then(() => {
        if (dead) return;
        return new Promise(resolve => native('relay', request.method, number, id,
                                             target, payload, resolve))
          .then(([code, body]) => {
            if (code === 409 || code === 410) { close(); return; }
            if (code >= 200 && code < 300) {
              respond(id, { result: JSON.parse(body) });
            } else {
              respond(id, { error: 'This app request was refused.' });
            }
          }).catch(close);
      });
    });
    frame.addEventListener('load', () => {
      if (loaded) {
        native('reload');
        close();
        return;
      }
      loaded = true;
      status.hidden = true;
    });
    frame.addEventListener('error', close);
    window.addEventListener('pagehide', close, { once: true });
    frame.src = entry;
    status.after(frame);
  }
)js";

}  // namespace

InstalledAppBindings::InstalledAppBindings(content::RenderFrame* frame)
    : RenderFrameObserver(frame) {}

InstalledAppBindings::~InstalledAppBindings() = default;

void InstalledAppBindings::DidCreateScriptContext(
    v8::Local<v8::Context> context,
    int32_t world_id) {
  if (world_id != 0 || !render_frame()->IsMainFrame()) {
    return;
  }
  const GURL url(render_frame()->GetWebFrame()->GetDocument().Url());
  if (url.SchemeIs(content::kChromeUIUntrustedScheme) &&
      url.host().starts_with("magican-install-") &&
      url.query() == "surface=scripted") {
    context_.Reset(v8::Isolate::GetCurrent(), context);
  }
}

void InstalledAppBindings::WillReleaseScriptContext(
    v8::Local<v8::Context> context,
    int32_t world_id) {
  if (world_id == 0 && !context_.IsEmpty() &&
      context_.Get(v8::Isolate::GetCurrent()) == context) {
    weak_.InvalidateWeakPtrs();
    host_.reset();
    context_.Reset();
  }
}

void InstalledAppBindings::DidFinishLoad() {
  if (context_.IsEmpty() || host_.is_bound()) {
    return;
  }
  render_frame()->GetBrowserInterfaceBroker().GetInterface(
      host_.BindNewPipeAndPassReceiver());
  host_->Open(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
      base::BindOnce(&InstalledAppBindings::Mount, weak_.GetWeakPtr()),
      std::optional<std::string>()));
}

void InstalledAppBindings::OnDestruct() {
  delete this;
}

void InstalledAppBindings::Mount(const std::optional<std::string>& entry) {
  if (!entry || context_.IsEmpty()) {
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
  v8::Local<v8::Script> source;
  v8::Local<v8::Value> mount;
  if (!gin::CreateFunctionTemplate(
           isolate, base::BindRepeating(&InstalledAppBindings::Invoke,
                                        weak_.GetWeakPtr()))
           ->GetFunction(context)
           .ToLocal(&native) ||
      !v8::Script::Compile(context, gin::StringToV8(isolate, kMount))
           .ToLocal(&source) ||
      !source->Run(context).ToLocal(&mount) || !mount->IsFunction()) {
    host_->Close();
    return;
  }
  v8::Local<v8::Value> args[] = {native, gin::StringToV8(isolate, *entry)};
  if (mount.As<v8::Function>()
          ->Call(context, v8::Undefined(isolate), 2, args)
          .IsEmpty()) {
    host_->Close();
  }
}

void InstalledAppBindings::Invoke(gin::Arguments* args) {
  std::string command;
  if (!host_.is_bound() || !args->GetNext(&command)) {
    return;
  }
  if (command == "close") {
    host_->Close();
    return;
  }
  if (command == "reload") {
    host_->NoteReload(base::DoNothingAs<void(bool)>());
    return;
  }
  if (command == "checkLink" || command == "openLink" ||
      command == "checkAssistant" || command == "openAssistant") {
    std::string value;
    v8::Local<v8::Function> callback;
    if (args->GetNext(&value) && args->GetNext(&callback)) {
      auto reply = mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&InstalledAppBindings::PromptReply, weak_.GetWeakPtr(),
                         v8::Global<v8::Function>(args->isolate(), callback)),
          std::optional<std::string>());
      if (command == "checkAssistant" || command == "openAssistant") {
        host_->AssistantDraft(value, command == "openAssistant",
                              std::move(reply));
      } else {
        host_->Link(value, command == "openLink", std::move(reply));
      }
    }
    return;
  }
  std::string method;
  uint32_t sequence;
  std::string id;
  std::string target;
  std::string payload;
  v8::Local<v8::Function> callback;
  if (command == "relay" && args->GetNext(&method) &&
      args->GetNext(&sequence) && args->GetNext(&id) &&
      args->GetNext(&target) && args->GetNext(&payload) &&
      args->GetNext(&callback)) {
    host_->Relay(method, sequence, id,
                 target.empty() ? std::nullopt : std::make_optional(target),
                 payload,
                 mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                     base::BindOnce(
                         &InstalledAppBindings::RelayReply, weak_.GetWeakPtr(),
                         v8::Global<v8::Function>(args->isolate(), callback)),
                     503, std::string()));
  }
}

void InstalledAppBindings::PromptReply(
    v8::Global<v8::Function> callback,
    const std::optional<std::string>& address) {
  if (context_.IsEmpty()) {
    return;
  }
  auto* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  auto context = context_.Get(isolate);
  v8::Context::Scope entered(context);
  v8::MicrotasksScope microtasks(context, v8::MicrotasksScope::kRunMicrotasks);
  v8::TryCatch try_catch(isolate);
  v8::Local<v8::Value> args[] = {v8::Null(isolate)};
  if (address) {
    args[0] = gin::StringToV8(isolate, *address);
  }
  auto ignored =
      callback.Get(isolate)->Call(context, v8::Undefined(isolate), 1, args);
  (void)ignored;
}

void InstalledAppBindings::RelayReply(v8::Global<v8::Function> callback,
                                      int32_t status,
                                      const std::string& body) {
  if (context_.IsEmpty()) {
    return;
  }
  auto* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  auto context = context_.Get(isolate);
  v8::Context::Scope entered(context);
  v8::MicrotasksScope microtasks(context, v8::MicrotasksScope::kRunMicrotasks);
  v8::TryCatch try_catch(isolate);
  v8::Local<v8::Value> fields[] = {v8::Integer::New(isolate, status),
                                   gin::StringToV8(isolate, body)};
  v8::Local<v8::Value> result[] = {v8::Array::New(isolate, fields, 2)};
  auto ignored =
      callback.Get(isolate)->Call(context, v8::Undefined(isolate), 1, result);
  (void)ignored;
}

}  // namespace magican
