// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/linux_workspace_window_session.h"

#include <stdint.h>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "base/callback_list.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/unguessable_token.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/startup/startup_custody.h"
#include "chrome/browser/magican/startup/startup_document.h"
#include "chrome/browser/magican/startup/startup_exchange.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "crypto/hash.h"
#include "crypto/secure_util.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::startup {
namespace {

using Identity = BrowserInitState::MagicanWorkspaceRestoreIdentity;
using Binding = BrowserWindowCreateParams::MagicanWorkspaceBinding;

constexpr char kMintPath[] = "/api/magician/v2/auth/session/workspace-window";

struct Admission {
  BearerTag tag;
  std::string authority;
  uint64_t route_revision;

  bool operator==(const Admission&) const = default;
};

bool NativeRouteMatches(uint64_t revision) {
  const auto route = edge::ReadSelectedSettingsEngineRoute();
  return route && route->revision == revision &&
         route->url == GURL(chrome::kMagicianEngineOrigin);
}

std::optional<std::string> ReadParentBearer(const BearerTag& expected) {
  const auto origin = credential::ParseApiOrigin(chrome::kMagicianEngineOrigin);
  if (!origin) {
    return std::nullopt;
  }
  auto item = credential::CopyStoredSecret(
      credential::kEngineSessionService,
      credential::EngineKeychainAccount(*origin), /*allow_ui=*/false);
  if (!item || !*item) {
    return std::nullopt;
  }
  auto bearer = credential::DecodeEngineSession(*origin, **item);
  std::ranges::fill(**item, '\0');
  if (!bearer || !*bearer) {
    return std::nullopt;
  }
  const auto tag = crypto::hash::Sha256(**bearer);
  if (!crypto::SecureMemEqual(tag, expected)) {
    std::ranges::fill(**bearer, '\0');
    return std::nullopt;
  }
  return std::move(*bearer);
}

void RevokeChild(CustodySession child) {
  auto transport = credential::CreateDirectLoopbackFetchTransport();
  LogoutCustodySession(child, *transport);
}

// Also revokes if the window closes while the reply is still queued.
class ChildSession {
 public:
  explicit ChildSession(CustodySession custody)
      : custody_(std::move(custody)) {}
  ~ChildSession() {
    base::ThreadPool::PostTask(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
        base::BindOnce(&RevokeChild, std::move(custody_)));
  }

  const CustodySession& custody() const { return custody_; }

 private:
  CustodySession custody_;
};

struct IssuedSession {
  Binding binding;
  std::unique_ptr<ChildSession> child;
};

std::optional<IssuedSession> Mint(Identity identity,
                                  Admission admission,
                                  scoped_refptr<CustodyLiveness> attempt) {
  if (!attempt->data.load() || !NativeRouteMatches(admission.route_revision)) {
    return std::nullopt;
  }
  auto body = base::WriteJson(
      base::DictValue().Set("workspace", identity.workspace_id));
  if (!body) {
    return std::nullopt;
  }
  const GURL engine(chrome::kMagicianEngineOrigin);
  auto parent = ReadParentBearer(admission.tag);
  if (!parent) {
    return std::nullopt;
  }
  credential::OutboundHttp request;
  request.method = "POST";
  request.url = engine.Resolve(kMintPath).spec();
  request.headers.emplace_back("authorization",
                               base::StrCat({"Bearer ", *parent}));
  std::ranges::fill(*parent, '\0');
  request.headers.emplace_back("content-type", "application/json");
  request.body = std::move(*body);
  request.has_body = true;

  auto transport = credential::CreateDirectLoopbackFetchTransport();
  std::optional<credential::InboundHttp> reply;
  if (attempt->data.load() && NativeRouteMatches(admission.route_revision)) {
    auto result = transport->Send(request);
    if (result) {
      reply.emplace(std::move(*result));
    }
  }
  std::ranges::fill(request.headers.front().second, '\0');
  if (!reply) {
    return std::nullopt;
  }

  Scope scope;
  auto custody = reply->status == 201
                     ? ParseCustodyLogin(engine, reply->body, &scope)
                     : std::nullopt;
  auto json =
      custody ? base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC)
              : std::nullopt;
  std::ranges::fill(reply->body, '\0');
  if (auto* token = json ? json->FindString("token") : nullptr) {
    std::ranges::fill(*token, '\0');
  }
  if (!custody) {
    return std::nullopt;
  }

  // Closing the window must never log out the parent, even if an incorrect
  // mint response echoed the login instead of creating a new session.
  const auto child_tag = crypto::hash::Sha256(custody->bearer());
  if (crypto::SecureMemEqual(child_tag, admission.tag)) {
    return std::nullopt;
  }

  // From this point any refusal, cancellation or dead window revokes the
  // issued child. The parent credential never becomes a window credential.
  auto child = std::make_unique<ChildSession>(std::move(*custody));
  const auto* sign_in_set = json ? json->FindString("sign_in_set") : nullptr;
  const auto* generation = json ? json->FindString("generation") : nullptr;
  const auto color = json ? json->FindInt("color_rgb") : std::nullopt;
  if (!attempt->data.load() ||
      scope != Scope{identity.principal, identity.workspace_id} ||
      !sign_in_set || *sign_in_set != identity.sign_in_set_id || !generation ||
      *generation != identity.generation || !color || *color < 0 ||
      *color > 0xffffff ||
      !VerifyCustodyWorkspaceBinding(child->custody(), *transport, scope,
                                     *sign_in_set, *generation)) {
    return std::nullopt;
  }
  auto live_parent = ReadParentBearer(admission.tag);
  if (!live_parent) {
    return std::nullopt;
  }
  std::ranges::fill(*live_parent, '\0');
  if (!attempt->data.load() || !NativeRouteMatches(admission.route_revision)) {
    return std::nullopt;
  }
  return IssuedSession{{identity.principal, identity.workspace_id, *sign_in_set,
                        static_cast<uint32_t>(*color), *generation},
                       std::move(child)};
}

std::optional<Identity> PersonalRestoreIdentity(
    BrowserWindowInterface& window) {
  if (!base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces) ||
      window.IsDeleteScheduled() ||
      window.GetType() != BrowserWindowInterface::TYPE_NORMAL) {
    return std::nullopt;
  }
  const auto* profile = window.GetProfile();
  const auto* init = BrowserInitState::From(&window);
  if (!profile || !profile->IsRegularProfile() ||
      profile->IsEnterpriseIsolatedModeProfile() ||
      profile->ShutdownStarted() || !init || init->magican_workspace()) {
    return std::nullopt;
  }
  auto identity = init->magican_workspace_restore_identity();
  // This window's own profile has the live login proof. Dedicated sign-in
  // sets need the parent-to-target profile mapping and their own host.
  if (!identity || identity->sign_in_set_id != "personal") {
    return std::nullopt;
  }
  return identity;
}

std::optional<credential::InboundHttp> SendRead(
    CustodySession child,
    const GURL& target,
    uint64_t route_revision,
    scoped_refptr<CustodyLiveness> live) {
  const auto current = [&] {
    return live->data.load() && child.expiry() > base::Time::Now() &&
           NativeRouteMatches(route_revision);
  };
  if (!current()) {
    return std::nullopt;
  }
  credential::OutboundHttp request;
  request.method = "GET";
  request.url = target.spec();
  request.headers.emplace_back("authorization",
                               base::StrCat({"Bearer ", child.bearer()}));
  auto transport = credential::CreateDirectLoopbackFetchTransport();
  auto response = transport->Send(request);
  std::ranges::fill(request.headers.front().second, '\0');
  return response && current() ? std::optional(std::move(*response))
                               : std::nullopt;
}

std::optional<GURL> WorkspaceReadUrl(std::string_view path) {
  constexpr std::string_view kPrefix = "/api/magician/v2/";
  if (path.size() > 4096 || !path.starts_with(kPrefix)) {
    return std::nullopt;
  }
  const GURL engine(chrome::kMagicianEngineOrigin);
  const GURL target = engine.Resolve(path);
  if (!url::Origin::Create(engine).IsSameOriginWith(target) ||
      target.has_username() || target.has_password() || target.has_ref() ||
      target.PathForRequestPiece() != path ||
      !target.path().starts_with(kPrefix) ||
      target.path().find_first_of("%\\") != std::string_view::npos ||
      target.path().find("//") != std::string_view::npos ||
      target.path().starts_with("/api/magician/v2/resource-authority/") ||
      (target.path().starts_with("/api/magician/v2/auth/") &&
       target.path() != "/api/magician/v2/auth/session")) {
    return std::nullopt;
  }
  return target;
}

}  // namespace

class LinuxWorkspaceWindowSession::State
    : public settings::EngineRouteObserver {
 public:
  State(BrowserWindowInterface& window,
        Identity identity,
        base::RepeatingClosure on_binding_changed)
      : window_(window.GetWeakPtr()),
        profile_key_(reinterpret_cast<uintptr_t>(window.GetProfile())),
        identity_(std::move(identity)),
        on_binding_changed_(std::move(on_binding_changed)) {
    TouchStartupProfile(*window.GetProfile());
    settings::AddEngineRouteObserver(this);
    listener_ = GetStartupSession().AddListener(base::BindRepeating(
        &State::OnStartupSession, weak_factory_.GetWeakPtr()));
    close_ = window.RegisterBrowserDidClose(base::BindRepeating(
        &State::OnWindowClosed, weak_factory_.GetWeakPtr()));
    Refresh();
  }

  ~State() override {
    weak_factory_.InvalidateWeakPtrs();
    GetStartupSession().RemoveListener(listener_);
    settings::RemoveEngineRouteObserver(this);
    on_binding_changed_.Reset();
    CancelColdParent();
    Cancel();
  }

  static State* Find(const BrowserWindowInterface& window) {
    const auto* init = BrowserInitState::From(&window);
    if (!init || !init->magican_workspace()) {
      return nullptr;
    }
    const auto found =
        BoundWindows().find(init->magican_workspace_session_key());
    if (found == BoundWindows().end()) {
      return nullptr;
    }
    State* state = found->second;
    if (state->window_.get() != &window || !state->child_ || !state->attempt_ ||
        !state->attempt_->data.load() ||
        state->child_->custody().expiry() <= base::Time::Now() ||
        state->CurrentAdmission() != state->last_attempt_) {
      return nullptr;
    }
    return state;
  }

  const base::UnguessableToken& key() const { return binding_key_; }

  bool StartRead(
      std::string path,
      base::OnceCallback<void(std::optional<credential::InboundHttp>)> reply) {
    auto target = WorkspaceReadUrl(path);
    if (!target) {
      return false;
    }
    const auto& child = child_->custody();
    CustodySession worker_session(child.engine(), child.record(),
                                  child.expiry(), std::string(child.bearer()));
    return base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&SendRead, std::move(worker_session), std::move(*target),
                       last_attempt_->route_revision, attempt_),
        std::move(reply));
  }

 private:
  static std::map<base::UnguessableToken, State*>& BoundWindows() {
    static base::NoDestructor<std::map<base::UnguessableToken, State*>> owners;
    return *owners;
  }

  std::optional<Admission> CurrentAdmission() const {
    if (!window_ || window_->IsDeleteScheduled()) {
      return std::nullopt;
    }
    auto& startup = GetStartupSession();
    if (startup.VerifiedScope(profile_key_) !=
        Scope{identity_.principal, "default"}) {
      return std::nullopt;
    }
    auto authority = startup.SessionAuthority(profile_key_);
    auto tag = startup.VerifiedSessionBearerTag(profile_key_);
    if (!authority || !tag) {
      return std::nullopt;
    }
    return Admission{*tag, std::move(*authority),
                     settings::EngineRouteRevision()};
  }

  void OnStartupSession(uintptr_t profile_key, bool auth_lost) {
    if (profile_key != profile_key_) {
      return;
    }
    if (auth_lost) {
      cold_parent_retired_ = true;
      CancelColdParent();
      Cancel();
      return;
    }
    Refresh();
  }

  void OnEngineRouteChanged(uint64_t revision) override {
    if (cold_parent_route_ != revision) {
      CancelColdParent();
    }
    Refresh();
  }

  void OnWindowClosed(BrowserWindowInterface*) {
    on_binding_changed_.Reset();
    CancelColdParent();
    Cancel();
    window_.reset();
  }

  void Cancel() {
    if (attempt_) {
      attempt_->data.store(false);
      attempt_.reset();
    }
    expiry_.Stop();
    child_.reset();
    const auto key = std::exchange(binding_key_, base::UnguessableToken());
    if (!key.is_empty()) {
      BoundWindows().erase(key);
    }
    if (!key.is_empty() && window_) {
      if (auto* init = BrowserInitState::From(window_.get())) {
        init->RetireRestoredMagicanWorkspace(key);
      }
      if (window_ && !window_->IsDeleteScheduled() && on_binding_changed_) {
        on_binding_changed_.Run();
      }
    }
  }

  void CancelColdParent() {
    if (cold_parent_) {
      cold_parent_->data.store(false);
      cold_parent_.reset();
    }
  }

  void TryColdParent() {
    if (!window_ || cold_parent_retired_ ||
        PersonalRestoreIdentity(*window_) != identity_ ||
        GetStartupSession().VerifiedScope(profile_key_)) {
      return;
    }
    const auto revision = settings::EngineRouteRevision();
    if (cold_parent_route_ == revision) {
      return;
    }
    auto alive = base::MakeRefCounted<CustodyLiveness>(std::in_place, true);
    if (StartWorkspaceColdParentGrant(profile_key_,
                                      Scope{identity_.principal, "default"},
                                      revision, alive)) {
      cold_parent_route_ = revision;
      cold_parent_ = std::move(alive);
    }
  }

  void Refresh() {
    auto admission = CurrentAdmission();
    if (admission && admission == last_attempt_) {
      return;
    }
    Cancel();
    if (!admission) {
      TryColdParent();
      return;
    }
    CancelColdParent();
    if (!window_ || PersonalRestoreIdentity(*window_) != identity_) {
      return;
    }
    last_attempt_ = *admission;
    attempt_ = base::MakeRefCounted<CustodyLiveness>(std::in_place, true);
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&Mint, identity_, *admission, attempt_),
        base::BindOnce(&State::Finish, weak_factory_.GetWeakPtr(), *admission,
                       attempt_));
  }

  void Finish(Admission admission,
              scoped_refptr<CustodyLiveness> attempt,
              std::optional<IssuedSession> issued) {
    if (attempt_ != attempt || !attempt->data.load() || !issued || !window_ ||
        PersonalRestoreIdentity(*window_) != identity_ ||
        CurrentAdmission() != admission ||
        issued->child->custody().expiry() <= base::Time::Now()) {
      return;
    }
    auto* init = BrowserInitState::From(window_.get());
    const auto key = base::UnguessableToken::Create();
    if (!init ||
        !init->AdoptRestoredMagicanWorkspace(std::move(issued->binding), key)) {
      return;
    }
    binding_key_ = key;
    child_ = std::move(issued->child);
    BoundWindows().emplace(key, this);
    expiry_.Start(FROM_HERE, child_->custody().expiry() - base::Time::Now(),
                  base::BindOnce(&State::Cancel, weak_factory_.GetWeakPtr()));
    on_binding_changed_.Run();
  }

  base::WeakPtr<BrowserWindowInterface> window_;
  const uintptr_t profile_key_;
  const Identity identity_;
  base::RepeatingClosure on_binding_changed_;
  uint64_t listener_ = 0;
  base::CallbackListSubscription close_;
  std::optional<uint64_t> cold_parent_route_;
  scoped_refptr<CustodyLiveness> cold_parent_;
  bool cold_parent_retired_ = false;
  std::optional<Admission> last_attempt_;
  scoped_refptr<CustodyLiveness> attempt_;
  base::UnguessableToken binding_key_;
  std::unique_ptr<ChildSession> child_;
  base::OneShotTimer expiry_;
  base::WeakPtrFactory<State> weak_factory_{this};
};

std::unique_ptr<LinuxWorkspaceWindowSession>
LinuxWorkspaceWindowSession::Restore(
    BrowserWindowInterface& window,
    base::RepeatingClosure on_binding_changed) {
  auto identity = PersonalRestoreIdentity(window);
  if (!identity) {
    return nullptr;
  }
  return std::unique_ptr<LinuxWorkspaceWindowSession>(
      new LinuxWorkspaceWindowSession(std::make_unique<State>(
          window, std::move(*identity), std::move(on_binding_changed))));
}

LinuxWorkspaceWindowSession::LinuxWorkspaceWindowSession(
    std::unique_ptr<State> state)
    : state_(std::move(state)) {}

LinuxWorkspaceWindowSession::~LinuxWorkspaceWindowSession() = default;

std::optional<base::UnguessableToken> LinuxWorkspaceWindowSession::CurrentKey(
    const BrowserWindowInterface& window) {
  const auto* state = State::Find(window);
  return state ? std::optional(state->key()) : std::nullopt;
}

bool LinuxWorkspaceWindowSession::StartRead(
    const BrowserWindowInterface& window,
    std::string path,
    base::OnceCallback<void(std::optional<credential::InboundHttp>)> reply) {
  auto* state = State::Find(window);
  return state && state->StartRead(std::move(path), std::move(reply));
}

}  // namespace magican::startup
