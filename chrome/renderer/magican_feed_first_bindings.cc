// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican_feed_first_bindings.h"

#include <map>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/no_destructor.h"
#include "base/task/sequenced_task_runner.h"
#include "build/build_config.h"
#include "chrome/common/magican_feed_first_url.h"
#include "chrome/common/magican_ui_origin.h"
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
#include "v8/include/v8-context.h"
#include "v8/include/v8-microtask-queue.h"
#include "v8/include/v8-object.h"
#include "v8/include/v8-primitive.h"
#include "v8/include/v8.h"

namespace magican {
namespace {

std::map<content::RenderFrame*, FeedFirstBindings*>& Registry() {
  static base::NoDestructor<std::map<content::RenderFrame*, FeedFirstBindings*>>
      registry;
  return *registry;
}

bool AllowDevOrigin() {
#if defined(OFFICIAL_BUILD)
  return false;
#else
  return true;
#endif
}

// SettingsBindings freezes window.magicanHost on these Mac documents. The
// paths match SettingsBindings' drop-lite, server and setup candidates.
// Linux has no settings binder, so this returns false there. On those Mac
// documents Feed-first installs an extensible host first, and Settings copies
// its methods on before freezing.
bool SettingsOwnsHost(const GURL& url) {
#if !BUILDFLAG(IS_MAC)
  return false;
#else
  const auto path = url.path();
  const bool drop_lite =
      (url.SchemeIsHTTPOrHTTPS() || chrome::IsPackagedMagicanUiUrl(url)) &&
      (path == "/home" || path == "/home/" || path == "/feed" ||
       path == "/feed/");
  const bool server =
      (url.SchemeIsHTTPOrHTTPS() || chrome::IsPackagedMagicanUiUrl(url)) &&
      (path == "/settings" || path == "/settings/" || path == "/hud" ||
       path == "/hud/" || path == "/login" || path == "/login/");
  const bool setup = url.SchemeIs("chrome") && path == "/" &&
                     (url.host() == "magican-setup" || url.host() == "magican-run");
  return drop_lite || server || setup;
#endif
}

bool SetProperty(v8::Local<v8::Context> context,
                 v8::Local<v8::Object> object,
                 const char* name,
                 v8::Local<v8::Value> value) {
  v8::Isolate* isolate = v8::Isolate::GetCurrent();
  return object->Set(context, gin::StringToV8(isolate, name), value)
      .FromMaybe(false);
}

v8::Local<v8::Function> NativeFunction(
    v8::Isolate* isolate,
    v8::Local<v8::Context> context,
    base::RepeatingCallback<void(gin::Arguments*)> callback) {
  v8::Local<v8::Function> function;
  if (!gin::CreateFunctionTemplate(isolate, std::move(callback))
           ->GetFunction(context)
           .ToLocal(&function)) {
    return v8::Local<v8::Function>();
  }
  return function;
}

}  // namespace

FeedFirstBindings::FeedFirstBindings(content::RenderFrame* frame)
    : RenderFrameObserver(frame), frame_(frame) {
  Registry().insert_or_assign(frame_.get(), this);
}

FeedFirstBindings::~FeedFirstBindings() {
  Registry().erase(frame_.get());
}

FeedFirstBindings* FeedFirstBindings::From(content::RenderFrame* frame) {
  const auto it = Registry().find(frame);
  return it == Registry().end() ? nullptr : it->second;
}

void FeedFirstBindings::DidCreateScriptContext(v8::Local<v8::Context> context,
                                               int32_t world_id) {
  if (world_id != 0 || !render_frame() || !render_frame()->IsMainFrame()) {
    return;
  }
  weak_factory_.InvalidateWeakPtrs();
  remote_.reset();
  client_.reset();
  installed_ = false;
  context_.Reset(v8::Isolate::GetCurrent(), context);
  render_frame()->GetBrowserInterfaceBroker().GetInterface(
      remote_.BindNewPipeAndPassReceiver());
  remote_->Attach(client_.BindNewPipeAndPassRemote(),
                  base::BindOnce(&FeedFirstBindings::OnAttach,
                                 weak_factory_.GetWeakPtr()));
  // U1's root load reads window.magicanHost before it awaits anything. A
  // mojo reply cannot arrive in this turn, so the object has to exist now.
  // Read, claim and sign-out still sync-call the browser, which admits the
  // document. Do not sync-call from here: commit is still on this stack.
  if (!render_frame()->GetWebFrame()) {
    return;
  }
  const GURL url(render_frame()->GetWebFrame()->GetDocument().Url());
  if (!chrome::IsMagicanStartupUrl(url, AllowDevOrigin())) {
    return;
  }
  // The packaged app is one document. /login or /today can be first, and a
  // later move to /home or /feed does not create a new script context. The
  // host is frozen, so feedFirst has to be on it now. U1 still ignores it
  // off those paths. Read, claim and retry fail until the committed URL is
  // an eligible feed path.
  InstallOwnHost(/*include_feed=*/true,
                 /*freeze_host=*/!SettingsOwnsHost(url));
}

void FeedFirstBindings::WillReleaseScriptContext(
    v8::Local<v8::Context> context,
    int32_t world_id) {
  if (world_id == 0 && !context_.IsEmpty() &&
      context_.Get(v8::Isolate::GetCurrent()) == context) {
    weak_factory_.InvalidateWeakPtrs();
    remote_.reset();
    client_.reset();
    context_.Reset();
    installed_ = false;
  }
}

void FeedFirstBindings::OnDestruct() {
  delete this;
}

void FeedFirstBindings::OnAttach(bool surface, bool feed_first) {
  if (!surface || context_.IsEmpty() || !render_frame() ||
      !render_frame()->GetWebFrame()) {
    return;
  }
  if (installed_) {
    return;
  }
  const GURL url(render_frame()->GetWebFrame()->GetDocument().Url());
  if (SettingsOwnsHost(url)) {
    return;
  }
  // Same reason as DidCreateScriptContext: keep feedFirst on the document.
  // `feed_first` is only the URL at attach time.
  (void)feed_first;
  InstallOwnHost(/*include_feed=*/true, /*freeze_host=*/true);
}

void FeedFirstBindings::CopyHostValues(v8::Local<v8::Context> context,
                                       v8::Local<v8::Value>* feed_first,
                                       v8::Local<v8::Value>* auth_retirement) {
  v8::Isolate* isolate = v8::Isolate::GetCurrent();
  *feed_first = v8::Null(isolate);
  *auth_retirement = v8::Null(isolate);
  if (!remote_.is_bound() || !remote_.is_connected()) {
    return;
  }
  bool surface = false;
  bool include_feed = false;
  if (!remote_->Admit(&surface, &include_feed) || !surface) {
    return;
  }
  v8::Local<v8::Value> host;
  MakeObjects(context, include_feed, /*freeze_host=*/true, feed_first,
              auth_retirement, &host);
}

void FeedFirstBindings::InstallOwnHost(bool include_feed, bool freeze_host) {
  if (installed_ || context_.IsEmpty() || !render_frame() ||
      !render_frame()->GetWebFrame()) {
    return;
  }
  v8::Isolate* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  const auto context = context_.Get(isolate);
  v8::MicrotasksScope microtasks(
      context, v8::MicrotasksScope::kDoNotRunMicrotasks);
  v8::Context::Scope entered(context);
  v8::Local<v8::Value> existing;
  if (context->Global()
          ->Get(context, gin::StringToV8(isolate, "magicanHost"))
          .ToLocal(&existing) &&
      existing->IsObject()) {
    return;
  }
  v8::Local<v8::Value> feed;
  v8::Local<v8::Value> auth;
  v8::Local<v8::Value> host;
  if (!MakeObjects(context, include_feed, freeze_host, &feed, &auth, &host) ||
      host.IsEmpty() || !host->IsObject()) {
    return;
  }
  if (!context->Global()
           ->DefineOwnProperty(context, gin::StringToV8(isolate, "magicanHost"),
                               host,
                               static_cast<v8::PropertyAttribute>(
                                   v8::ReadOnly | v8::DontDelete))
           .FromMaybe(false)) {
    return;
  }
  installed_ = true;
  if (!freeze_host) {
    // SettingsBindings copies dropLite or settings methods onto this object
    // and then dispatches magicanhostready. An early event would run Lite
    // before those methods exist.
    return;
  }
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(
          &FeedFirstBindings::Dispatch, weak_factory_.GetWeakPtr(),
          std::u16string(
              u"window.dispatchEvent(new Event('magicanhostready'));")));
}

bool FeedFirstBindings::MakeObjects(v8::Local<v8::Context> context,
                                    bool include_feed,
                                    bool freeze_host,
                                    v8::Local<v8::Value>* feed_first,
                                    v8::Local<v8::Value>* auth_retirement,
                                    v8::Local<v8::Value>* host) {
  v8::Isolate* isolate = v8::Isolate::GetCurrent();
  const auto weak = weak_factory_.GetWeakPtr();
  v8::Local<v8::Function> read = NativeFunction(
      isolate, context, base::BindRepeating(&FeedFirstBindings::Read, weak));
  v8::Local<v8::Function> allows = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::AllowsSaved, weak));
  v8::Local<v8::Function> claim = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::ClaimLaunch, weak));
  v8::Local<v8::Function> retry = NativeFunction(
      isolate, context, base::BindRepeating(&FeedFirstBindings::Retry, weak));
  v8::Local<v8::Function> sign_out = NativeFunction(
      isolate, context, base::BindRepeating(&FeedFirstBindings::SignOut, weak));
  v8::Local<v8::Function> retire = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::RetireCredential, weak));
  if (read.IsEmpty() || allows.IsEmpty() || claim.IsEmpty() ||
      retry.IsEmpty() || sign_out.IsEmpty() || retire.IsEmpty()) {
    return false;
  }
  v8::Local<v8::Object> auth = v8::Object::New(isolate);
  if (!SetProperty(context, auth, "version", v8::Integer::New(isolate, 1)) ||
      !SetProperty(context, auth, "signOut", sign_out) ||
      !SetProperty(context, auth, "retireCredential", retire) ||
      !auth->SetIntegrityLevel(context, v8::IntegrityLevel::kFrozen)
           .FromMaybe(false)) {
    return false;
  }
  *auth_retirement = auth;
  v8::Local<v8::Object> host_object = v8::Object::New(isolate);
  if (!SetProperty(context, host_object, "authRetirement", auth)) {
    return false;
  }
  if (include_feed) {
    v8::Local<v8::Object> feed = v8::Object::New(isolate);
    if (!SetProperty(context, feed, "version", v8::Integer::New(isolate, 1)) ||
        !SetProperty(context, feed, "read", read) ||
        !SetProperty(context, feed, "allowsSaved", allows) ||
        !SetProperty(context, feed, "claimLaunch", claim) ||
        !SetProperty(context, feed, "retry", retry) ||
        !feed->SetIntegrityLevel(context, v8::IntegrityLevel::kFrozen)
             .FromMaybe(false) ||
        !SetProperty(context, host_object, "feedFirst", feed)) {
      return false;
    }
    *feed_first = feed;
  } else {
    *feed_first = v8::Null(isolate);
  }
  if (freeze_host &&
      !host_object->SetIntegrityLevel(context, v8::IntegrityLevel::kFrozen)
           .FromMaybe(false)) {
    return false;
  }
  *host = host_object;
  return true;
}

void FeedFirstBindings::Dispatch(const std::u16string& script) {
  if (!render_frame() || context_.IsEmpty()) {
    return;
  }
  render_frame()->ExecuteJavaScript(script);
}

void FeedFirstBindings::Read(gin::Arguments* arguments) {
  v8::Isolate* isolate = arguments->isolate();
  std::string json;
  if (!remote_.is_connected() || !remote_->Read(&json) || json.empty()) {
    arguments->Return(v8::Local<v8::Value>(v8::Null(isolate)));
    return;
  }
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  v8::Local<v8::Value> parsed;
  if (!v8::JSON::Parse(context, gin::StringToV8(isolate, json))
           .ToLocal(&parsed)) {
    arguments->Return(v8::Local<v8::Value>(v8::Null(isolate)));
    return;
  }
  arguments->Return(parsed);
}

void FeedFirstBindings::AllowsSaved(gin::Arguments* arguments) {
  std::string authority;
  std::string revision;
  bool allowed = false;
  if (arguments->GetNext(&authority) && arguments->GetNext(&revision) &&
      authority.size() <= 256 && revision.size() <= 512 &&
      remote_.is_connected()) {
    remote_->AllowsSaved(authority, revision, &allowed);
  }
  arguments->Return(allowed);
}

void FeedFirstBindings::ClaimLaunch(gin::Arguments* arguments) {
  bool claimed = false;
  if (remote_.is_connected()) {
    remote_->ClaimLaunch(&claimed);
  }
  arguments->Return(claimed);
}

void FeedFirstBindings::SignOut(gin::Arguments* arguments) {
  (void)arguments;
  if (remote_.is_connected()) {
    remote_->SignOut();
  }
}

void FeedFirstBindings::RetireCredential(gin::Arguments* arguments) {
  std::string bearer;
  bool retired = false;
  if (arguments->GetNext(&bearer) && bearer.size() <= 4096 &&
      remote_.is_connected()) {
    remote_->RetireCredential(bearer, &retired);
  }
  (void)retired;
}

void FeedFirstBindings::Retry(gin::Arguments* arguments) {
  v8::Isolate* isolate = arguments->isolate();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return;
  }
  arguments->Return(resolver->GetPromise());
  std::string generation;
  if (!arguments->GetNext(&generation) || generation.size() > 128 ||
      !remote_.is_connected()) {
    (void)resolver->Resolve(context, v8::Boolean::New(isolate, false));
    return;
  }
  remote_->Retry(
      generation,
      mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&FeedFirstBindings::RetryDone,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Promise::Resolver>(isolate, resolver)),
          false));
}

void FeedFirstBindings::RetryDone(v8::Global<v8::Promise::Resolver> resolver,
                                  bool accepted) {
  if (context_.IsEmpty() || !render_frame() || !render_frame()->GetWebFrame()) {
    return;
  }
  v8::Isolate* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  const auto context = context_.Get(isolate);
  v8::MicrotasksScope microtasks(context,
                                 v8::MicrotasksScope::kRunMicrotasks);
  v8::Context::Scope entered(context);
  (void)resolver.Get(isolate)->Resolve(context,
                                      v8::Boolean::New(isolate, accepted));
}

void FeedFirstBindings::ContextChanged() {
  Dispatch(u"window.dispatchEvent(new Event('magican-feed-first-changed'));");
}

void FeedFirstBindings::AuthLost() {
  Dispatch(u"window.dispatchEvent(new Event('magican-feed-first-auth-lost'));");
}

}  // namespace magican
