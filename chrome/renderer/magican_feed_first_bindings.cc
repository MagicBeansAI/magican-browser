// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican_feed_first_bindings.h"

#include <algorithm>
#include <map>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/no_destructor.h"
#include "base/task/sequenced_task_runner.h"
#include "build/build_config.h"
#include "chrome/common/magican_feed_first_url.h"
#include "chrome/common/magican_ui_origin.h"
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

// Leave an extensible host for SettingsBindings to finish and freeze.
bool SettingsOwnsHost(const GURL& url) {
#if BUILDFLAG(IS_LINUX)
  return chrome::IsPackagedMagicanUiUrl(url) ||
         chrome::IsMagicanDropBridgeUrl(url);
#elif !BUILDFLAG(IS_MAC)
  return chrome::IsMagicanDropBridgeUrl(url);
#else
  const auto path = url.path();
  const bool server =
      (url.SchemeIsHTTPOrHTTPS() || chrome::IsPackagedMagicanUiUrl(url)) &&
      (path == "/settings" || path == "/settings/" || path == "/hud" ||
       path == "/hud/" || path == "/login" || path == "/login/");
  const bool setup = url.SchemeIs("chrome") && path == "/" &&
                     (url.host() == "magican-setup" || url.host() == "magican-run");
  return chrome::IsMagicanDropBridgeUrl(url) || server || setup;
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

v8::Local<v8::Value> Take(gin::Arguments* arguments) {
  v8::Local<v8::Value> value = arguments->PeekNext();
  if (value.IsEmpty() || !arguments->Skip()) {
    return v8::Local<v8::Value>();
  }
  return value;
}

bool ReadString(v8::Local<v8::Context> context,
                v8::Local<v8::Object> object,
                const char* name,
                std::string* out,
                size_t max_chars) {
  v8::Isolate* isolate = v8::Isolate::GetCurrent();
  v8::Local<v8::Value> value;
  if (!object->Get(context, gin::StringToV8(isolate, name)).ToLocal(&value) ||
      !value->IsString()) {
    return false;
  }
  *out = gin::V8ToString(isolate, value);
  return out->size() <= max_chars;
}

v8::Local<v8::Promise::Resolver> StartPromise(gin::Arguments* arguments) {
  v8::Isolate* isolate = arguments->isolate();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return v8::Local<v8::Promise::Resolver>();
  }
  arguments->Return(resolver->GetPromise());
  return resolver;
}

void ResolveValue(v8::Local<v8::Promise::Resolver> resolver,
                  v8::Local<v8::Value> value) {
  if (resolver.IsEmpty()) {
    return;
  }
  v8::Isolate* isolate = v8::Isolate::GetCurrent();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  (void)resolver->Resolve(context, value);
}

bool ReadScopeFields(v8::Local<v8::Context> context,
                    v8::Local<v8::Object> object,
                    std::string* principal,
                    std::string* workspace) {
  return ReadString(context, object, "principal", principal, 128) &&
         ReadString(context, object, "workspace", workspace, 128) &&
         !principal->empty() && !workspace->empty();
}

bool ReadScope(v8::Local<v8::Context> context,
               v8::Local<v8::Object> object,
               std::string* principal,
               std::string* workspace) {
  v8::Isolate* isolate = v8::Isolate::GetCurrent();
  v8::Local<v8::Value> scope;
  if (!object->Get(context, gin::StringToV8(isolate, "scope"))
           .ToLocal(&scope) ||
      !scope->IsObject()) {
    return false;
  }
  return ReadScopeFields(context, scope.As<v8::Object>(), principal, workspace);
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
  studio_reply_.reset();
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
    studio_reply_.reset();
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
#if BUILDFLAG(IS_MAC)
  if (!freeze_host) {
    // SettingsBindings copies Drop or Settings methods onto this object
    // and then dispatches magicanhostready.
    return;
  }
#endif
  // Linux also announces Feed-first if the prospective Drop binder is refused,
  // for example on a dev loopback page outside the selected origin.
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
  v8::Local<v8::Function> focus_address_bar = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::FocusAddressBar, weak));
  v8::Local<v8::Function> focus_composer_bar = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::FocusComposerBar, weak));
  v8::Local<v8::Function> open_floor_draft = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::OpenFloorDraft, weak));
  v8::Local<v8::Function> open_floor_link_draft = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::OpenFloorLinkDraft, weak));
  v8::Local<v8::Function> focus_run_bar = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::FocusRunBar, weak));
  v8::Local<v8::Function> browse_welcome_tab = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::BrowseWelcomeTab, weak));
  v8::Local<v8::Function> return_to_welcome_stage = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::ReturnToWelcomeStage, weak));
  v8::Local<v8::Function> sign_out = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::SignOut, weak, true));
  v8::Local<v8::Function> retire_for_workspace = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::SignOut, weak, false));
  v8::Local<v8::Function> retire = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::RetireCredential, weak));
  v8::Local<v8::Function> queue_read = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::QueueRead, weak));
  v8::Local<v8::Function> queue_enqueue = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::QueueEnqueue, weak));
  v8::Local<v8::Function> queue_inspect = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::QueueInspect, weak));
  v8::Local<v8::Function> queue_cancel = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::QueueCancel, weak));
  v8::Local<v8::Function> queue_bind = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::QueueBind, weak));
  v8::Local<v8::Function> queue_refresh = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::QueueRefreshSource, weak));
  v8::Local<v8::Function> queue_claim = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::QueueClaim, weak));
  v8::Local<v8::Function> queue_finish = NativeFunction(
      isolate, context,
      base::BindRepeating(&FeedFirstBindings::QueueFinish, weak));
  if (read.IsEmpty() || allows.IsEmpty() || claim.IsEmpty() ||
      focus_address_bar.IsEmpty() || focus_composer_bar.IsEmpty() ||
      open_floor_draft.IsEmpty() || open_floor_link_draft.IsEmpty() ||
      focus_run_bar.IsEmpty() || browse_welcome_tab.IsEmpty() ||
      return_to_welcome_stage.IsEmpty() || retry.IsEmpty() ||
      sign_out.IsEmpty() || retire_for_workspace.IsEmpty() ||
      retire.IsEmpty() || queue_read.IsEmpty() || queue_enqueue.IsEmpty() ||
      queue_inspect.IsEmpty() || queue_cancel.IsEmpty() ||
      queue_bind.IsEmpty() || queue_refresh.IsEmpty() ||
      queue_claim.IsEmpty() || queue_finish.IsEmpty()) {
    return false;
  }
  v8::Local<v8::Object> auth = v8::Object::New(isolate);
  if (!SetProperty(context, auth, "version", v8::Integer::New(isolate, 1)) ||
      !SetProperty(context, auth, "signOut", sign_out) ||
      !SetProperty(context, auth, "retireForWorkspaceSwitch",
                   retire_for_workspace) ||
      !SetProperty(context, auth, "retireCredential", retire) ||
      !auth->SetIntegrityLevel(context, v8::IntegrityLevel::kFrozen)
           .FromMaybe(false)) {
    return false;
  }
  *auth_retirement = auth;
  v8::Local<v8::Object> host_object = v8::Object::New(isolate);
  // AU1.shell.F7: every packaged page may ask its window's floor bar to take
  // focus ("Start in the bar"). The Mac /vibe studio binding below replaces
  // this on that one page with its draft-aware studio focus.
  // The draft-bearing /chat link hands its words to the same floor
  // (openFloorDraft); the browser admits the same pages as focusBar. It is
  // published only where the draft lease can be granted (Mac): on Linux the
  // live authority always refuses a page source, so the method is absent and
  // the page keeps the words.
  if (!SetProperty(context, host_object, "focusBar", focus_composer_bar) ||
      !SetProperty(context, host_object, "focusRunBar", focus_run_bar)) {
    return false;
  }
  if constexpr (chrome::MagicanFloorDraftAdvertised()) {
    if (!SetProperty(context, host_object, "openFloorDraft", open_floor_draft)) {
      return false;
    }
  }
  if constexpr (BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)) {
    if (!SetProperty(context, host_object, "openFloorLinkDraft",
                     open_floor_link_draft)) {
      return false;
    }
  }
#if BUILDFLAG(IS_MAC)
  const GURL url(render_frame()->GetWebFrame()->GetDocument().Url());
  if (chrome::IsPackagedMagicanUiUrl(url) && url.path() == "/vibe") {
    auto focus = NativeFunction(
        isolate, context,
        base::BindRepeating(&FeedFirstBindings::FocusStudioReply, weak));
    auto transfer = NativeFunction(
        isolate, context,
        base::BindRepeating(&FeedFirstBindings::TransferStudioDraft, weak));
    auto pick = NativeFunction(
        isolate, context,
        base::BindRepeating(&FeedFirstBindings::PickStudioPreviewElement, weak));
    if (focus.IsEmpty() || transfer.IsEmpty() || pick.IsEmpty() ||
        !SetProperty(context, host_object, "focusBar", focus) ||
        !SetProperty(context, host_object, "transferStudioDraft", transfer) ||
        !SetProperty(context, host_object, "pickStudioPreviewElement", pick)) {
      return false;
    }
  }
#endif
  if (!SetProperty(context, host_object, "authRetirement", auth)) {
    return false;
  }
  if (include_feed) {
    v8::Local<v8::Object> feed = v8::Object::New(isolate);
    v8::Local<v8::Object> queue = v8::Object::New(isolate);
    if (!SetProperty(context, queue, "version", v8::Integer::New(isolate, 1)) ||
        !SetProperty(context, queue, "nativeDropIntake",
                     v8::Boolean::New(isolate, true)) ||
        !SetProperty(context, queue, "read", queue_read) ||
        !SetProperty(context, queue, "enqueue", queue_enqueue) ||
        !SetProperty(context, queue, "inspect", queue_inspect) ||
        !SetProperty(context, queue, "cancel", queue_cancel) ||
        !SetProperty(context, queue, "bind", queue_bind) ||
        !SetProperty(context, queue, "refreshSource", queue_refresh) ||
        !SetProperty(context, queue, "claim", queue_claim) ||
        !SetProperty(context, queue, "finish", queue_finish) ||
        !queue->SetIntegrityLevel(context, v8::IntegrityLevel::kFrozen)
             .FromMaybe(false)) {
      return false;
    }
#if BUILDFLAG(IS_MAC)
    if (chrome::IsPackagedMagicanUiUrl(url)) {
      auto welcome_completion = NativeFunction(
          isolate, context,
          base::BindRepeating(&FeedFirstBindings::ReadWelcomeCompletion, weak));
      if (welcome_completion.IsEmpty() ||
          !SetProperty(context, feed, "readWelcomeCompletion",
                       welcome_completion)) {
        return false;
      }
    }
#endif
    if (!SetProperty(context, feed, "version", v8::Integer::New(isolate, 1)) ||
        !SetProperty(context, feed, "read", read) ||
        !SetProperty(context, feed, "allowsSaved", allows) ||
        !SetProperty(context, feed, "claimLaunch", claim) ||
        !SetProperty(context, feed, "retry", retry) ||
        !SetProperty(context, feed, "focusAddressBar", focus_address_bar) ||
        !SetProperty(context, feed, "browseWelcomeTab", browse_welcome_tab) ||
        !SetProperty(context, feed, "returnToWelcomeStage",
                     return_to_welcome_stage) ||
        !SetProperty(context, feed, "requestQueue", queue) ||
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

bool FeedFirstBindings::EnsureStudioReplyRemote() {
#if BUILDFLAG(IS_MAC)
  if (!render_frame() || !render_frame()->GetWebFrame()) {
    return false;
  }
  const GURL url(render_frame()->GetWebFrame()->GetDocument().Url());
  if (!chrome::IsPackagedMagicanUiUrl(url) || url.path() != "/vibe") {
    return false;
  }
  if (!studio_reply_.is_bound() || !studio_reply_.is_connected()) {
    studio_reply_.reset();
    render_frame()->GetBrowserInterfaceBroker().GetInterface(
        studio_reply_.BindNewPipeAndPassReceiver());
  }
  return true;
#else
  return false;
#endif
}

void FeedFirstBindings::Read(gin::Arguments* arguments) {
  v8::Isolate* isolate = arguments->isolate();
  bool studio_reply_available = false;
  if (EnsureStudioReplyRemote() &&
      studio_reply_->Read(&studio_reply_available) && studio_reply_available) {
    auto context = isolate->GetCurrentContext();
    auto state = v8::Object::New(isolate);
    if (SetProperty(context, state, "nativeComposer", v8::True(isolate)) &&
        SetProperty(context, state, "studioDev", v8::True(isolate))) {
      arguments->Return(state);
      return;
    }
  }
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

void FeedFirstBindings::SignOut(bool logout, gin::Arguments* arguments) {
  v8::Isolate* isolate = arguments->isolate();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return;
  }
  arguments->Return(resolver->GetPromise());
  using Result = chrome::mojom::StartupRetirementResult;
  std::string bearer;
  if (!arguments->GetNext(&bearer) || bearer.empty() || bearer.size() > 4096 ||
      !remote_.is_connected()) {
    std::ranges::fill(bearer, '\0');
    (void)resolver->Resolve(context, v8::Boolean::New(isolate, false));
    return;
  }
  remote_->SignOut(
      logout, bearer,
      mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&FeedFirstBindings::SignOutDone,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Promise::Resolver>(isolate, resolver)),
          Result::kFailed));
  std::ranges::fill(bearer, '\0');
}

void FeedFirstBindings::SignOutDone(
    v8::Global<v8::Promise::Resolver> resolver,
    chrome::mojom::StartupRetirementResult result) {
  using Result = chrome::mojom::StartupRetirementResult;
  if (result != Result::kStale) {
    ResolveBoolean(std::move(resolver), result == Result::kRetired);
    return;
  }
  if (context_.IsEmpty() || !render_frame() || !render_frame()->GetWebFrame()) {
    return;
  }
  v8::Isolate* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  const auto context = context_.Get(isolate);
  v8::MicrotasksScope microtasks(context, v8::MicrotasksScope::kRunMicrotasks);
  v8::Context::Scope entered(context);
  (void)resolver.Get(isolate)->Resolve(context,
                                       gin::StringToV8(isolate, "stale"));
}

void FeedFirstBindings::RetireCredential(gin::Arguments* arguments) {
  std::string bearer;
  if (arguments->GetNext(&bearer) && bearer.size() <= 4096 &&
      remote_.is_connected()) {
    remote_->RetireCredential(bearer, base::DoNothing());
  }
  std::ranges::fill(bearer, '\0');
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
          base::BindOnce(&FeedFirstBindings::ResolveBoolean,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Promise::Resolver>(isolate, resolver)),
          false));
}

void FeedFirstBindings::FocusStudioReply(gin::Arguments* arguments) {
  v8::Isolate* isolate = arguments->isolate();
  auto context = isolate->GetCurrentContext();
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return;
  }
  arguments->Return(resolver->GetPromise());
  if (!EnsureStudioReplyRemote()) {
    (void)resolver->Resolve(context, v8::False(isolate));
    return;
  }
  studio_reply_->Focus(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
      base::BindOnce(&FeedFirstBindings::ResolveBoolean,
                     weak_factory_.GetWeakPtr(),
                     v8::Global<v8::Promise::Resolver>(isolate, resolver)),
      false));
}

void FeedFirstBindings::TransferStudioDraft(gin::Arguments* arguments) {
  auto* isolate = arguments->isolate();
  auto context = isolate->GetCurrentContext();
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return;
  }
  arguments->Return(resolver->GetPromise());
  std::string text;
  std::string context_json;
  if (!arguments->GetNext(&text) || text.size() > 16384 ||
      (arguments->Length() > 1 && !arguments->GetNext(&context_json)) ||
      context_json.size() > 256 * 1024 || !EnsureStudioReplyRemote()) {
    (void)resolver->Resolve(context, v8::False(isolate));
    return;
  }
  studio_reply_->TransferDraft(
      text, context_json,
      mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&FeedFirstBindings::ResolveBoolean,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Promise::Resolver>(isolate, resolver)),
          false));
}

void FeedFirstBindings::PickStudioPreviewElement(gin::Arguments* arguments) {
  auto* isolate = arguments->isolate();
  auto context = isolate->GetCurrentContext();
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return;
  }
  arguments->Return(resolver->GetPromise());
  double x;
  double y;
  if (arguments->Length() != 2 || !arguments->GetNext(&x) ||
      !arguments->GetNext(&y) || !EnsureStudioReplyRemote()) {
    (void)resolver->Resolve(context, v8::False(isolate));
    return;
  }
  studio_reply_->PickPreviewElement(
      x, y,
      mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&FeedFirstBindings::ResolveBoolean,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Promise::Resolver>(isolate, resolver)),
          false));
}

void FeedFirstBindings::FocusAddressBar(gin::Arguments* arguments) {
  v8::Isolate* isolate = arguments->isolate();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return;
  }
  arguments->Return(resolver->GetPromise());
  if (!remote_.is_connected()) {
    (void)resolver->Resolve(context, v8::Boolean::New(isolate, false));
    return;
  }
  remote_->FocusAddressBar(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
      base::BindOnce(&FeedFirstBindings::ResolveBoolean,
                     weak_factory_.GetWeakPtr(),
                     v8::Global<v8::Promise::Resolver>(isolate, resolver)),
      false));
}

void FeedFirstBindings::FocusComposerBar(gin::Arguments* arguments) {
  v8::Isolate* isolate = arguments->isolate();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return;
  }
  arguments->Return(resolver->GetPromise());
  // The optional page argument is a lane hint only ({lane}); it is never a
  // draft or a destination, so it is not forwarded. The browser admits the
  // page, not the payload, and answers false when it refuses.
  if (!remote_.is_connected()) {
    (void)resolver->Resolve(context, v8::Boolean::New(isolate, false));
    return;
  }
  remote_->FocusComposerBar(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
      base::BindOnce(&FeedFirstBindings::ResolveBoolean,
                     weak_factory_.GetWeakPtr(),
                     v8::Global<v8::Promise::Resolver>(isolate, resolver)),
      false));
}

void FeedFirstBindings::OpenFloorDraft(gin::Arguments* arguments) {
  v8::Isolate* isolate = arguments->isolate();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return;
  }
  arguments->Return(resolver->GetPromise());
  // AU1.shell.F7: exactly one string, the person's words. No mode, session,
  // destination or send flag is read or forwarded. The browser rechecks the
  // text, the page, the window and the gesture.
  std::string text;
  if (!remote_.is_bound() || !remote_.is_connected() ||
      arguments->Length() != 1 || !arguments->GetNext(&text) ||
      !chrome::IsMagicanFloorDraftText(text)) {
    (void)resolver->Resolve(context, v8::Boolean::New(isolate, false));
    return;
  }
  remote_->OpenFloorDraft(
      text, mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                base::BindOnce(&FeedFirstBindings::ResolveBoolean,
                               weak_factory_.GetWeakPtr(),
                               v8::Global<v8::Promise::Resolver>(isolate,
                                                                 resolver)),
                false));
}

void FeedFirstBindings::OpenFloorLinkDraft(gin::Arguments* arguments) {
  auto* isolate = arguments->isolate();
  const auto context = isolate->GetCurrentContext();
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return;
  }
  arguments->Return(resolver->GetPromise());
  if (!remote_.is_bound() || !remote_.is_connected() || arguments->Length()) {
    (void)resolver->Resolve(context, v8::Boolean::New(isolate, false));
    return;
  }
  remote_->OpenFloorLinkDraft(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
      base::BindOnce(&FeedFirstBindings::ResolveBoolean,
                     weak_factory_.GetWeakPtr(),
                     v8::Global<v8::Promise::Resolver>(isolate, resolver)),
      false));
}

void FeedFirstBindings::FocusRunBar(gin::Arguments* arguments) {
  auto* isolate = arguments->isolate();
  const auto context = isolate->GetCurrentContext();
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return;
  }
  arguments->Return(resolver->GetPromise());
  v8::Local<v8::Object> options;
  std::string mode;
  if (!remote_.is_bound() || !remote_.is_connected() ||
      arguments->Length() != 1 || !arguments->GetNext(&options) ||
      !gin::Dictionary(isolate, options).Get("mode", &mode) ||
      (mode != "do" && mode != "dev")) {
    (void)resolver->Resolve(context, v8::Boolean::New(isolate, false));
    return;
  }
  using Mode = chrome::mojom::RunBarMode;
  remote_->FocusRunBar(
      mode == "do" ? Mode::kDo : Mode::kDev,
      mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&FeedFirstBindings::ResolveBoolean,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Promise::Resolver>(isolate, resolver)),
          false));
}

void FeedFirstBindings::BrowseWelcomeTab(gin::Arguments* arguments) {
  v8::Isolate* isolate = arguments->isolate();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return;
  }
  arguments->Return(resolver->GetPromise());
  if (!remote_.is_connected()) {
    (void)resolver->Resolve(context, v8::Boolean::New(isolate, false));
    return;
  }
  remote_->BrowseWelcomeTab(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
      base::BindOnce(&FeedFirstBindings::ResolveBoolean,
                     weak_factory_.GetWeakPtr(),
                     v8::Global<v8::Promise::Resolver>(isolate, resolver)),
      false));
}

void FeedFirstBindings::ReturnToWelcomeStage(gin::Arguments* arguments) {
  v8::Isolate* isolate = arguments->isolate();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return;
  }
  arguments->Return(resolver->GetPromise());
  if (!remote_.is_connected()) {
    (void)resolver->Resolve(context, v8::Boolean::New(isolate, false));
    return;
  }
  remote_->ReturnToWelcomeStage(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
      base::BindOnce(&FeedFirstBindings::ResolveBoolean,
                     weak_factory_.GetWeakPtr(),
                     v8::Global<v8::Promise::Resolver>(isolate, resolver)),
      false));
}

void FeedFirstBindings::ResolveBoolean(
    v8::Global<v8::Promise::Resolver> resolver,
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

void FeedFirstBindings::ReadWelcomeCompletion(gin::Arguments* arguments) {
  auto resolver = StartPromise(arguments);
  if (resolver.IsEmpty()) {
    return;
  }
  if (!remote_.is_connected()) {
    ResolveValue(resolver, v8::Null(arguments->isolate()));
    return;
  }
  remote_->ReadWelcomeCompletion(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
      base::BindOnce(
          &FeedFirstBindings::ResolveJson, weak_factory_.GetWeakPtr(),
          v8::Global<v8::Promise::Resolver>(arguments->isolate(), resolver)),
      std::string()));
}

void FeedFirstBindings::QueueRead(gin::Arguments* arguments) {
  v8::Isolate* isolate = arguments->isolate();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  std::string json = "[]";
  if (remote_.is_connected()) {
    remote_->QueueRead(&json);
  }
  v8::Local<v8::Value> parsed;
  if (!v8::JSON::Parse(context, gin::StringToV8(isolate, json))
           .ToLocal(&parsed) ||
      !parsed->IsArray()) {
    arguments->Return(v8::Local<v8::Value>(v8::Array::New(isolate, 0)));
    return;
  }
  arguments->Return(parsed);
}

void FeedFirstBindings::QueueEnqueue(gin::Arguments* arguments) {
  v8::Local<v8::Promise::Resolver> resolver = StartPromise(arguments);
  v8::Isolate* isolate = arguments->isolate();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  bool accepted = false;
  v8::Local<v8::Value> raw = Take(arguments);
  if (!resolver.IsEmpty() && !raw.IsEmpty() && raw->IsObject() &&
      remote_.is_connected()) {
    v8::Local<v8::Object> input = raw.As<v8::Object>();
    std::string kind;
    std::string text;
    std::string authority;
    if (ReadString(context, input, "kind", &kind, 16) &&
        ReadString(context, input, "text", &text, 4096) &&
        ReadString(context, input, "authority", &authority, 256)) {
      std::string principal;
      std::string workspace;
      v8::Local<v8::Value> scope;
      if (!input->Get(context, gin::StringToV8(isolate, "scope"))
               .ToLocal(&scope)) {
        scope = v8::Undefined(isolate);
      }
      const bool present = !scope->IsUndefined() && !scope->IsNull();
      if (!present ||
          (scope->IsObject() &&
           ReadScopeFields(context, scope.As<v8::Object>(), &principal,
                           &workspace))) {
        if (kind == "dev") {
          std::string project;
          if (present &&
              ReadString(context, input, "devProjectId", &project, 256)) {
            remote_->QueueEnqueueDev(text, project, authority, principal,
                                     workspace, &accepted);
          }
        } else {
          remote_->QueueEnqueue(kind, text, authority, present, principal,
                                workspace, &accepted);
        }
      }
    }
  }
  ResolveValue(resolver, v8::Boolean::New(isolate, accepted));
}

void FeedFirstBindings::QueueInspect(gin::Arguments* arguments) {
  v8::Local<v8::Promise::Resolver> resolver = StartPromise(arguments);
  v8::Isolate* isolate = arguments->isolate();
  std::string id;
  std::string authority;
  bool found = false;
  std::string text;
  if (arguments->GetNext(&id) && arguments->GetNext(&authority) &&
      id.size() <= 128 && authority.size() <= 256 && remote_.is_connected()) {
    remote_->QueueInspect(id, authority, &found, &text);
  }
  if (!found) {
    ResolveValue(resolver, v8::Null(isolate));
    return;
  }
  ResolveValue(resolver, gin::StringToV8(isolate, text));
}

void FeedFirstBindings::QueueCancel(gin::Arguments* arguments) {
  v8::Local<v8::Promise::Resolver> resolver = StartPromise(arguments);
  v8::Isolate* isolate = arguments->isolate();
  std::string id;
  std::string authority;
  if (arguments->GetNext(&id) && arguments->GetNext(&authority) &&
      id.size() <= 128 && authority.size() <= 256 && remote_.is_connected()) {
    remote_->QueueCancel(
        id, authority,
        mojo::WrapCallbackWithDefaultInvokeIfNotRun(
            base::BindOnce(
                &FeedFirstBindings::ResolveBoolean, weak_factory_.GetWeakPtr(),
                v8::Global<v8::Promise::Resolver>(isolate, resolver)),
            false));
    return;
  }
  ResolveValue(resolver, v8::Boolean::New(isolate, false));
}

void FeedFirstBindings::QueueBind(gin::Arguments* arguments) {
  v8::Local<v8::Promise::Resolver> resolver = StartPromise(arguments);
  v8::Isolate* isolate = arguments->isolate();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  std::string id;
  std::string authority;
  bool bound = false;
  v8::Local<v8::Value> raw;
  if (arguments->GetNext(&id) && arguments->GetNext(&authority) &&
      id.size() <= 128 && authority.size() <= 256) {
    raw = Take(arguments);
  }
  std::string principal;
  std::string workspace;
  if (!raw.IsEmpty() && raw->IsObject() && remote_.is_connected() &&
      ReadScopeFields(context, raw.As<v8::Object>(), &principal, &workspace)) {
    remote_->QueueBind(id, authority, principal, workspace, &bound);
  }
  ResolveValue(resolver, v8::Boolean::New(isolate, bound));
}

void FeedFirstBindings::QueueRefreshSource(gin::Arguments* arguments) {
  v8::Local<v8::Promise::Resolver> resolver = StartPromise(arguments);
  v8::Isolate* isolate = arguments->isolate();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  std::string id;
  std::string authority;
  bool refreshed = false;
  v8::Local<v8::Value> raw;
  if (arguments->GetNext(&id) && arguments->GetNext(&authority) &&
      id.size() <= 128 && authority.size() <= 256) {
    raw = Take(arguments);
  }
  std::string principal;
  std::string workspace;
  if (!raw.IsEmpty() && raw->IsObject() && remote_.is_connected() &&
      ReadScopeFields(context, raw.As<v8::Object>(), &principal, &workspace)) {
    remote_->QueueRefreshSource(id, authority, principal, workspace,
                                &refreshed);
  }
  ResolveValue(resolver, v8::Boolean::New(isolate, refreshed));
}

void FeedFirstBindings::QueueClaim(gin::Arguments* arguments) {
  v8::Local<v8::Promise::Resolver> resolver = StartPromise(arguments);
  if (resolver.IsEmpty()) {
    return;
  }
  v8::Isolate* isolate = arguments->isolate();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  std::string id;
  std::string stage;
  v8::Local<v8::Value> raw;
  if (!arguments->GetNext(&id) || !arguments->GetNext(&stage) ||
      id.size() > 128 || stage.size() > 16) {
    ResolveValue(resolver, v8::Null(isolate));
    return;
  }
  raw = Take(arguments);
  std::string authority;
  std::string principal;
  std::string workspace;
  if (raw.IsEmpty() || !raw->IsObject() || !remote_.is_connected() ||
      !ReadString(context, raw.As<v8::Object>(), "authority", &authority,
                  256) ||
      !ReadScope(context, raw.As<v8::Object>(), &principal, &workspace)) {
    ResolveValue(resolver, v8::Null(isolate));
    return;
  }
  remote_->QueueClaim(
      id, stage, authority, principal, workspace,
      mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&FeedFirstBindings::ResolveJson,
                         weak_factory_.GetWeakPtr(),
                         v8::Global<v8::Promise::Resolver>(isolate, resolver)),
          std::string()));
}

void FeedFirstBindings::ResolveJson(v8::Global<v8::Promise::Resolver> resolver,
                                    const std::string& json) {
  if (context_.IsEmpty() || !render_frame() || !render_frame()->GetWebFrame()) {
    return;
  }
  v8::Isolate* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  const auto context = context_.Get(isolate);
  v8::MicrotasksScope microtasks(context, v8::MicrotasksScope::kRunMicrotasks);
  v8::Context::Scope entered(context);
  v8::Local<v8::Value> value = v8::Null(isolate);
  if (!json.empty()) {
    v8::Local<v8::Value> parsed;
    if (v8::JSON::Parse(context, gin::StringToV8(isolate, json))
            .ToLocal(&parsed)) {
      value = parsed;
    }
  }
  (void)resolver.Get(isolate)->Resolve(context, value);
}

void FeedFirstBindings::QueueFinish(gin::Arguments* arguments) {
  v8::Local<v8::Promise::Resolver> resolver = StartPromise(arguments);
  v8::Isolate* isolate = arguments->isolate();
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  std::string lease;
  v8::Local<v8::Value> raw;
  if (arguments->GetNext(&lease) && lease.size() <= 128) {
    raw = Take(arguments);
  }
  std::string stage;
  std::string receipt;
  if (!raw.IsEmpty() && raw->IsObject() && remote_.is_connected() &&
      ReadString(context, raw.As<v8::Object>(), "stage", &stage, 32)) {
    (void)ReadString(context, raw.As<v8::Object>(), "receiptId", &receipt, 512);
    remote_->QueueFinish(lease, stage, receipt);
  }
  ResolveValue(resolver, v8::Undefined(isolate));
}

void FeedFirstBindings::ContextChanged() {
  Dispatch(u"window.dispatchEvent(new Event('magican-feed-first-changed'));");
}

void FeedFirstBindings::AuthLost() {
  Dispatch(u"window.dispatchEvent(new Event('magican-feed-first-auth-lost'));");
}

}  // namespace magican
