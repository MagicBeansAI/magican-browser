// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/linux_workspace_window_session.h"

#include <stdint.h>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>

#include "base/callback_list.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/functional/function_ref.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/strings/strcat.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/unguessable_token.h"
#include "base/values.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/startup/linux_workspace_tape.h"
#include "chrome/browser/magican/startup/startup_custody.h"
#include "chrome/browser/magican/startup/startup_document.h"
#include "chrome/browser/magican/startup/startup_exchange.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/magican/startup/tape_branch_target.h"
#include "chrome/browser/magican/startup/workspace_sign_in_path.h"
#include "chrome/browser/profiles/keep_alive/profile_keep_alive_types.h"
#include "chrome/browser/profiles/keep_alive/scoped_profile_keep_alive.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/profiles/profiles_state.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "crypto/hash.h"
#include "crypto/secure_util.h"
#include "ui/base/page_transition_types.h"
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

bool EligibleProfile(const Profile* profile) {
  return profile && profile->IsRegularProfile() &&
         !profile->IsEnterpriseIsolatedModeProfile() &&
         !profile->ShutdownStarted();
}

std::optional<base::FilePath> RestoreLoginPath(BrowserWindowInterface& window,
                                               const Identity& identity) {
  if (!base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces) ||
      window.IsDeleteScheduled() ||
      window.GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      !EligibleProfile(window.GetProfile()) || !g_browser_process) {
    return std::nullopt;
  }
  const auto* init = BrowserInitState::From(&window);
  auto* manager = g_browser_process->profile_manager();
  const auto* local_state = g_browser_process->local_state();
  if (!init || init->magican_workspace_restore_identity() != identity ||
      !manager || !local_state) {
    return std::nullopt;
  }

  const auto& window_path = window.GetProfile()->GetPath();
  auto& profiles = manager->GetProfileAttributesStorage();
  const auto* target = profiles.GetProfileAttributesWithPath(window_path);
  if (!target || target->IsSigninRequired()) {
    return std::nullopt;
  }
  const auto& mappings = local_state->GetDict(prefs::kMagicanWorkspaceProfiles);
  const std::string personal_key =
      base::StrCat({identity.principal, "/personal"});
  const bool dedicated = identity.sign_in_set_id != "personal";
  if (target->IsMagicanSignInSet() != dedicated) {
    return std::nullopt;
  }
  if (!dedicated && !mappings.contains(personal_key)) {
    // The ordinary Personal path authenticates its own profile's grant.
    // A separate cookie jar can never take this path.
    return window_path;
  }
  const auto parent =
      MappedSignInProfile(mappings, personal_key, manager->user_data_dir());
  if (!parent) {
    return std::nullopt;
  }
  if (!dedicated) {
    return *parent == window_path ? parent : std::nullopt;
  }

  const auto expected_target = MappedSignInProfile(
      mappings,
      base::StrCat({identity.principal, "/", identity.sign_in_set_id}),
      manager->user_data_dir());
  const auto* login_entry = profiles.GetProfileAttributesWithPath(*parent);
  return expected_target == window_path && *parent != window_path &&
                 login_entry && !login_entry->IsMagicanSignInSet() &&
                 !login_entry->IsSigninRequired()
             ? parent
             : std::nullopt;
}

constexpr char kPrincipalLookPath[] = "/api/magician/v2/you/preferences";

std::optional<credential::InboundHttp> SendScopedRequest(
    std::string_view bearer,
    const GURL& target,
    base::FunctionRef<bool()> current,
    std::string body = {}) {
  if (!current()) {
    return std::nullopt;
  }
  credential::OutboundHttp request;
  request.method = body.empty() ? "GET" : "POST";
  request.url = target.spec();
  request.headers.emplace_back("authorization",
                               base::StrCat({"Bearer ", bearer}));
  if (!body.empty()) {
    request.headers.emplace_back("content-type", "application/json");
    request.body = std::move(body);
    request.has_body = true;
  }
  auto transport = credential::CreateDirectLoopbackFetchTransport();
  auto response = transport->Send(request);
  std::ranges::fill(request.headers.front().second, '\0');
  return response && current() ? std::optional(std::move(*response))
                               : std::nullopt;
}

std::optional<credential::InboundHttp> SendRead(
    const CustodySession& child,
    const GURL& target,
    uint64_t route_revision,
    scoped_refptr<CustodyLiveness> live) {
  return SendScopedRequest(child.bearer(), target, [&] {
    return live->data.load() && child.expiry() > base::Time::Now() &&
           NativeRouteMatches(route_revision);
  });
}

std::optional<std::string> ParseLook(
    const std::optional<credential::InboundHttp>& reply) {
  if (!reply || reply->status != 200 || reply->body.size() > 4096) {
    return std::nullopt;
  }
  const auto json =
      base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  const auto* look = json ? json->FindString("look") : nullptr;
  return look && (*look == "standard" || *look == "terminal")
             ? std::make_optional(*look)
             : std::nullopt;
}

bool PersonalLookWindow(const BrowserWindowInterface& window) {
  const auto* init = BrowserInitState::From(&window);
  return init && !init->RequiresMagicanWorkspaceSession();
}

std::optional<std::string> ReadPersonalLook(BearerTag tag,
                                            uint64_t route_revision) {
  const auto current = [&] { return NativeRouteMatches(route_revision); };
  if (!current()) {
    return std::nullopt;
  }
  auto bearer = ReadParentBearer(tag);
  if (!bearer) {
    return std::nullopt;
  }
  const auto response = SendScopedRequest(
      *bearer, GURL(chrome::kMagicianEngineOrigin).Resolve(kPrincipalLookPath),
      current);
  std::ranges::fill(*bearer, '\0');
  return ParseLook(response);
}

std::optional<GURL> WorkspaceReadUrl(std::string_view path) {
  constexpr std::string_view kPrefix = "/api/magician/v2/";
  if (path.size() > 4096 || !path.starts_with(kPrefix)) {
    return std::nullopt;
  }
  const GURL engine(chrome::kMagicianEngineOrigin);
  const GURL target = engine.Resolve(path);
  constexpr std::string_view kInstallation =
      "/api/magician/v2/apps/installations/";
  const std::string_view target_path = target.path();
  const auto app_path = target_path.starts_with(kInstallation)
                            ? target_path.substr(kInstallation.size())
                            : std::string_view();
  const auto app_segment = app_path.find('/');
  const bool scripted =
      app_segment != std::string_view::npos &&
      app_path.substr(app_segment).starts_with("/custom-surface-v1/");
  if (!url::Origin::Create(engine).IsSameOriginWith(target) ||
      target.has_username() || target.has_password() || target.has_ref() ||
      target.PathForRequestPiece() != path ||
      !target.path().starts_with(kPrefix) ||
      target.path().find_first_of("%\\") != std::string_view::npos ||
      target.path().find("//") != std::string_view::npos || scripted ||
      target.path().starts_with("/api/magician/v2/resource-authority/") ||
      (target.path().starts_with("/api/magician/v2/auth/") &&
       target.path() != "/api/magician/v2/auth/session")) {
    return std::nullopt;
  }
  return target;
}

struct DedicatedLaunch {
  Identity identity;
  base::WeakPtr<Profile> parent;
  Admission admission;
  base::RepeatingCallback<bool()> source_current;

  std::string Key() const {
    return base::StrCat({identity.principal, "/", identity.sign_in_set_id});
  }

  std::string PersonalKey() const {
    return base::StrCat({identity.principal, "/personal"});
  }

  bool Current() const {
    if (!source_current.Run() || !EligibleProfile(parent.get()) ||
        settings::EngineRouteRevision() != admission.route_revision) {
      return false;
    }
    auto& startup = GetStartupSession();
    const auto key = reinterpret_cast<uintptr_t>(parent.get());
    return startup.VerifiedScope(key) == Scope{identity.principal, "default"} &&
           startup.SessionAuthority(key) == admission.authority &&
           startup.MatchesSessionBearerTag(key, admission.tag);
  }
};

bool CanAssignProfilePath(const base::DictValue& mappings,
                          std::string_view key,
                          const base::FilePath& path) {
  const auto directory = path.BaseName().AsUTF8Unsafe();
  return std::ranges::none_of(mappings, [&](const auto& entry) {
    return entry.first != key && entry.second.is_string() &&
           entry.second.GetString() == directory;
  });
}

void ShowDedicatedWindow(DedicatedLaunch launch,
                         base::FilePath profile_path,
                         base::Time proof_expires,
                         base::ScopedClosureRunner release,
                         base::OnceCallback<void(bool)> reply) {
  auto* manager =
      g_browser_process ? g_browser_process->profile_manager() : nullptr;
  auto* local_state =
      g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!manager || !local_state || !launch.Current() ||
      proof_expires <= base::Time::Now()) {
    std::move(reply).Run(false);
    return;
  }
  const auto& mappings = local_state->GetDict(prefs::kMagicanWorkspaceProfiles);
  auto* profile = manager->GetProfileByPath(profile_path);
  const auto* entry =
      manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(
          profile_path);
  if (!EligibleProfile(profile) || !entry || !entry->IsMagicanSignInSet() ||
      entry->IsSigninRequired() ||
      MappedSignInProfile(mappings, launch.Key(), manager->user_data_dir()) !=
          profile_path ||
      MappedSignInProfile(mappings, launch.PersonalKey(),
                          manager->user_data_dir()) !=
          launch.parent->GetPath()) {
    std::move(reply).Run(false);
    return;
  }
  const auto& row = launch.identity;
  auto reference = base::WriteJson(base::DictValue()
                                       .Set("principal", row.principal)
                                       .Set("workspace", row.workspace_id)
                                       .Set("sign_in_set", row.sign_in_set_id)
                                       .Set("generation", row.generation));
  if (!reference || reference->size() > 512) {
    std::move(reply).Run(false);
    return;
  }
  BrowserWindowCreateParams params(*profile, /*from_user_gesture=*/true);
  params.should_trigger_session_restore = false;
  // The window starts fenced. Its own startup State verifies these hints
  // against the engine and issues the session it will keep.
  params.magican_workspace_restore_hint = row.workspace_id;
  params.magican_workspace_restore_reference = std::move(*reference);
  CreateBrowserWindow(
      std::move(params),
      base::BindOnce(
          [](DedicatedLaunch launch, base::Time expires,
             base::ScopedClosureRunner release,
             base::OnceCallback<void(bool)> reply,
             BrowserWindowInterface* browser) {
            if (!browser || !browser->GetWindow() ||
                browser->IsDeleteScheduled()) {
              std::move(reply).Run(false);
              return;
            }
            if (!launch.Current() || expires <= base::Time::Now()) {
              browser->GetWindow()->Close();
              std::move(reply).Run(false);
              return;
            }
            auto owner = browser->GetWeakPtr();
            auto* tab = chrome::AddSelectedTabWithURL(
                browser,
                GURL(chrome::kPackagedMagicanUiOrigin).Resolve("/feed"),
                ui::PAGE_TRANSITION_AUTO_BOOKMARK);
            if (!owner || owner->IsDeleteScheduled() || !owner->GetWindow()) {
              std::move(reply).Run(false);
              return;
            }
            if (!tab) {
              owner->GetWindow()->Close();
              std::move(reply).Run(false);
              return;
            }
            owner->GetWindow()->Show();
            std::move(reply).Run(true);
          },
          std::move(launch), proof_expires, std::move(release),
          std::move(reply)));
}

void FinishDedicatedProfile(DedicatedLaunch launch,
                            base::FilePath path,
                            bool created,
                            base::Time proof_expires,
                            base::ScopedClosureRunner release,
                            base::OnceCallback<void(bool)> reply,
                            Profile* profile) {
  auto* manager =
      g_browser_process ? g_browser_process->profile_manager() : nullptr;
  auto* local_state =
      g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!manager || !local_state || !EligibleProfile(profile) ||
      profile->GetPath() != path ||
      path.DirName() != manager->user_data_dir()) {
    std::move(reply).Run(false);
    return;
  }
  auto& storage = manager->GetProfileAttributesStorage();
  auto* entry = storage.GetProfileAttributesWithPath(path);
  if (!entry || entry->IsSigninRequired()) {
    std::move(reply).Run(false);
    return;
  }
  if (created) {
    // A newly allocated sign-in-set profile remains out of ordinary profile
    // pickers even if the launching Settings document has since left.
    entry->SetIsMagicanSignInSet();
  }
  if (!entry->IsMagicanSignInSet() || !launch.Current() ||
      proof_expires <= base::Time::Now()) {
    std::move(reply).Run(false);
    return;
  }
  const auto parent_path = launch.parent->GetPath();
  const auto* parent_entry = storage.GetProfileAttributesWithPath(parent_path);
  const auto& mappings = local_state->GetDict(prefs::kMagicanWorkspaceProfiles);
  const auto corresponds = [&](std::string_view key,
                               const base::FilePath& expected) {
    return mappings.contains(key)
               ? MappedSignInProfile(mappings, key, manager->user_data_dir()) ==
                     expected
               : CanAssignProfilePath(mappings, key, expected);
  };
  if (parent_path == path ||
      parent_path.DirName() != manager->user_data_dir() || !parent_entry ||
      parent_entry->IsMagicanSignInSet() || parent_entry->IsSigninRequired() ||
      !corresponds(launch.PersonalKey(), parent_path) ||
      !corresponds(launch.Key(), path)) {
    std::move(reply).Run(false);
    return;
  }
  {
    ScopedDictPrefUpdate update(local_state, prefs::kMagicanWorkspaceProfiles);
    update->Set(launch.PersonalKey(), parent_path.BaseName().AsUTF8Unsafe());
    update->Set(launch.Key(), path.BaseName().AsUTF8Unsafe());
  }
  local_state->CommitPendingWrite(
      base::BindOnce(&ShowDedicatedWindow, std::move(launch), std::move(path),
                     proof_expires, std::move(release), std::move(reply)));
}

void PrepareDedicatedProfile(DedicatedLaunch launch,
                             base::ScopedClosureRunner release,
                             base::OnceCallback<void(bool)> reply,
                             std::optional<IssuedSession> proof) {
  auto* manager =
      g_browser_process ? g_browser_process->profile_manager() : nullptr;
  auto* local_state =
      g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!proof || !manager || !local_state || !launch.Current() ||
      proof->child->custody().expiry() <= base::Time::Now()) {
    std::move(reply).Run(false);
    return;
  }
  const auto& mappings = local_state->GetDict(prefs::kMagicanWorkspaceProfiles);
  const auto parent_path = launch.parent->GetPath();
  const auto personal = launch.PersonalKey();
  const auto* parent_entry =
      manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(
          parent_path);
  if (parent_path.DirName() != manager->user_data_dir() || !parent_entry ||
      parent_entry->IsMagicanSignInSet() || parent_entry->IsSigninRequired() ||
      !CanAssignProfilePath(mappings, personal, parent_path) ||
      (mappings.contains(personal) &&
       MappedSignInProfile(mappings, personal, manager->user_data_dir()) !=
           parent_path)) {
    std::move(reply).Run(false);
    return;
  }
  const auto key = launch.Key();
  const bool creating = !mappings.contains(key);
  const auto path =
      creating ? std::optional(manager->GenerateNextProfileDirectoryPath())
               : MappedSignInProfile(mappings, key, manager->user_data_dir());
  if (!path || path->empty() ||
      (creating && !profiles::IsProfileCreationAllowed())) {
    std::move(reply).Run(false);
    return;
  }
  if (!creating) {
    const auto* existing =
        manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(
            *path);
    if (!existing || !existing->IsMagicanSignInSet() ||
        existing->IsSigninRequired()) {
      std::move(reply).Run(false);
      return;
    }
  }
  auto complete = base::BindOnce(
      &FinishDedicatedProfile, std::move(launch), *path, creating,
      proof->child->custody().expiry(), std::move(release), std::move(reply));
  if (creating) {
    manager->CreateProfileAsync(*path, std::move(complete));
  } else {
    manager->LoadProfileByPath(*path, /*incognito=*/false, std::move(complete));
  }
}

}  // namespace

class LinuxWorkspaceWindowSession::State
    : public settings::EngineRouteObserver,
      public ProfileObserver,
      public ProfileAttributesStorage::Observer {
 public:
  State(BrowserWindowInterface& window,
        Identity identity,
        base::FilePath login_path,
        base::RepeatingClosure on_binding_changed)
      : window_(window.GetWeakPtr()),
        identity_(std::move(identity)),
        login_path_(std::move(login_path)),
        on_binding_changed_(std::move(on_binding_changed)) {
    settings::AddEngineRouteObserver(this);
    listener_ = GetStartupSession().AddListener(base::BindRepeating(
        &State::OnStartupSession, weak_factory_.GetWeakPtr()));
    close_ = window.RegisterBrowserDidClose(base::BindRepeating(
        &State::OnWindowClosed, weak_factory_.GetWeakPtr()));
    mappings_.Init(g_browser_process->local_state());
    mappings_.Add(prefs::kMagicanWorkspaceProfiles,
                  base::BindRepeating(&State::OnMappingChanged,
                                      weak_factory_.GetWeakPtr()));
    auto* manager = g_browser_process->profile_manager();
    attributes_.Observe(&manager->GetProfileAttributesStorage());
    if (login_path_ == window.GetProfile()->GetPath()) {
      OnLoginLoaded(window.GetProfile());
    } else if (auto* login = manager->GetProfileByPath(login_path_)) {
      OnLoginLoaded(login);
    } else {
      manager->LoadProfileByPath(
          login_path_, /*incognito=*/false,
          base::BindOnce(&State::OnLoginLoaded, weak_factory_.GetWeakPtr()));
    }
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

  StudioPreviewReader BindStudioPreviewReader(GURL target) {
    // Keep the copied bearer inside native custody for the lifetime of the
    // frame proof. Retiring this window invalidates all its reader copies.
    const auto& child = child_->custody();
    using ReadCustody = base::RefCountedData<CustodySession>;
    auto reader = base::MakeRefCounted<ReadCustody>(
        std::in_place, child.engine(), child.record(), child.expiry(),
        std::string(child.bearer()));
    return base::BindRepeating(
        [](scoped_refptr<ReadCustody> reader, const GURL& target,
           uint64_t route_revision, scoped_refptr<CustodyLiveness> liveness) {
          return SendRead(reader->data, target, route_revision, liveness);
        },
        std::move(reader), std::move(target), last_attempt_->route_revision,
        attempt_);
  }

  InstalledAppReader BindInstalledAppReader(
      GURL launch,
      GURL view,
      scoped_refptr<CustodyLiveness> document) {
    const auto& child = child_->custody();
    using ReadCustody = base::RefCountedData<CustodySession>;
    auto reader = base::MakeRefCounted<ReadCustody>(
        std::in_place, child.engine(), child.record(), child.expiry(),
        std::string(child.bearer()));
    return base::BindRepeating(
        [](scoped_refptr<ReadCustody> reader, const GURL& launch,
           const GURL& view, uint64_t route_revision,
           scoped_refptr<CustodyLiveness> attempt,
           scoped_refptr<CustodyLiveness> document, bool read_view) {
          return SendScopedRequest(
              reader->data.bearer(), read_view ? view : launch, [&] {
                return document->data.load() && attempt->data.load() &&
                       reader->data.expiry() > base::Time::Now() &&
                       NativeRouteMatches(route_revision);
              });
        },
        std::move(reader), std::move(launch), std::move(view),
        last_attempt_->route_revision, attempt_, std::move(document));
  }

  bool StartRead(
      std::string path,
      base::OnceCallback<void(std::optional<credential::InboundHttp>)> reply) {
    auto target = WorkspaceReadUrl(path);
    if (!target) {
      return false;
    }
    return Read(std::move(*target), std::move(reply));
  }

  bool Read(
      GURL target,
      base::OnceCallback<void(std::optional<credential::InboundHttp>)> reply) {
    const auto& child = child_->custody();
    CustodySession worker_session(child.engine(), child.record(),
                                  child.expiry(), std::string(child.bearer()));
    return base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&SendRead, std::move(worker_session), std::move(target),
                       last_attempt_->route_revision, attempt_),
        std::move(reply));
  }

  WorkspaceQueueTransport BindStartupQueueTransport() const {
    const auto& child = child_->custody();
    return base::BindRepeating(
        [](const CustodySession& child, const Scope& scope,
           uint64_t route_revision, scoped_refptr<CustodyLiveness> window,
           std::string_view method, std::string_view path, std::string body,
           base::RepeatingCallback<bool()> document) {
          auto admit = base::BindRepeating(
              [](uint64_t revision, base::Time expiry,
                 scoped_refptr<CustodyLiveness> live, bool retiring,
                 const base::RepeatingCallback<bool()>& source) {
                return (retiring || live->data.load()) &&
                       NativeRouteMatches(revision) &&
                       expiry > base::Time::Now() && (!source || source.Run());
              },
              route_revision, child.expiry(), window,
              path == "/api/magician/v2/startup/workspace/retire",
              std::move(document));
          return SendWorkspaceQueueHttp(child, scope, method, path,
                                        std::move(body), std::move(admit));
        },
        CustodySession(child.engine(), child.record(), child.expiry(),
                       std::string(child.bearer())),
        Scope{identity_.principal, identity_.workspace_id},
        last_attempt_->route_revision, attempt_);
  }

  WorkspaceQueueAccess BindStartupQueueAccess() const {
    return {
        BindStartupQueueTransport(),
        base::BindRepeating(
            [](const Identity& identity, const Admission& admission,
               scoped_refptr<CustodyLiveness> window,
               base::RepeatingCallback<bool()> document)
                -> WorkspaceQueueTransport {
              if (!document.Run() || !window->data.load()) {
                return {};
              }
              auto issued = Mint(identity, admission, window);
              if (!issued || !window->data.load() || !document.Run()) {
                return {};
              }
              using ChildHold =
                  base::RefCountedData<std::unique_ptr<ChildSession>>;
              auto child =
                  base::MakeRefCounted<ChildHold>(std::move(issued->child));
              return base::BindRepeating(
                  [](scoped_refptr<ChildHold> child, const Scope& scope,
                     uint64_t revision, scoped_refptr<CustodyLiveness> window,
                     std::string_view method, std::string_view path,
                     std::string body, base::RepeatingCallback<bool()> source) {
                    const auto& custody = child->data->custody();
                    auto admit = base::BindRepeating(
                        [](uint64_t revision, base::Time expiry,
                           scoped_refptr<CustodyLiveness> window, bool retiring,
                           const base::RepeatingCallback<bool()>& source) {
                          return (retiring || window->data.load()) &&
                                 NativeRouteMatches(revision) &&
                                 expiry > base::Time::Now() &&
                                 (!source || source.Run());
                        },
                        revision, custody.expiry(), window,
                        path == "/api/magician/v2/startup/workspace/retire",
                        std::move(source));
                    return SendWorkspaceQueueHttp(custody, scope, method, path,
                                                  std::move(body),
                                                  std::move(admit));
                  },
                  std::move(child),
                  Scope{identity.principal, identity.workspace_id},
                  admission.route_revision, std::move(window));
            },
            identity_, *last_attempt_, attempt_)};
  }

  bool RequestTape(
      GURL target,
      std::string body,
      scoped_refptr<CustodyLiveness> source,
      base::OnceCallback<void(std::optional<credential::InboundHttp>)> reply,
      bool encode_frame = false) {
    const auto& child = child_->custody();
    CustodySession worker(child.engine(), child.record(), child.expiry(),
                          std::string(child.bearer()));
    return base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(
            [](CustodySession child, GURL url, std::string body,
               uint64_t route_revision, scoped_refptr<CustodyLiveness> attempt,
               scoped_refptr<CustodyLiveness> source, bool encode_frame) {
              auto result = SendScopedRequest(
                  child.bearer(), url,
                  [&] {
                    return source->data.load() && attempt->data.load() &&
                           child.expiry() > base::Time::Now() &&
                           NativeRouteMatches(route_revision);
                  },
                  std::move(body));
              if (result && encode_frame) {
                auto frame = LinuxWorkspaceTape::Frame(*result);
                if (frame.empty() || !source->data.load() ||
                    !attempt->data.load() ||
                    !NativeRouteMatches(route_revision)) {
                  return std::optional<credential::InboundHttp>();
                }
                result->headers.clear();
                result->body = std::move(frame);
              }
              return result;
            },
            std::move(worker), std::move(target), std::move(body),
            last_attempt_->route_revision, attempt_, std::move(source),
            encode_frame),
        std::move(reply));
  }

 private:
  bool OwnsLoginMapping() const {
    return !profile_retired_ && window_ &&
           RestoreLoginPath(*window_, identity_) == login_path_;
  }

  void OnLoginLoaded(Profile* login) {
    if (!EligibleProfile(login) || login->GetPath() != login_path_ ||
        !OwnsLoginMapping()) {
      return;
    }
    if (login != window_->GetProfile()) {
      login_keep_alive_ = ScopedProfileKeepAlive::TryAcquire(
          login, ProfileKeepAliveOrigin::kAppWindow);
      if (!login_keep_alive_) {
        return;
      }
    }
    login_ = login->GetWeakPtr();
    login_observation_.Observe(login);
    TouchStartupProfile(*login);
    Refresh();
  }

  uintptr_t LoginKey() const {
    return reinterpret_cast<uintptr_t>(login_.get());
  }

  bool IsBindingProfilePath(const base::FilePath& path) const {
    return path == login_path_ ||
           (window_ && path == window_->GetProfile()->GetPath());
  }

  void OnMappingChanged() {
    if (!OwnsLoginMapping()) {
      // A changed mapping cannot steal a window already bound to this path.
      profile_retired_ = true;
      CancelColdParent();
      Cancel();
    }
  }

  void OnProfileWillBeRemoved(const base::FilePath& path) override {
    if (IsBindingProfilePath(path)) {
      profile_retired_ = true;
      CancelColdParent();
      Cancel();
    }
  }

  void OnProfileSigninRequiredChanged(const base::FilePath& path) override {
    if (IsBindingProfilePath(path)) {
      OnMappingChanged();
    }
  }

  void OnProfileIsOmittedChanged(const base::FilePath& path) override {
    if (IsBindingProfilePath(path)) {
      OnMappingChanged();
    }
  }

  void OnProfileWillBeDestroyed(Profile* profile) override {
    login_observation_.Reset();
    login_.reset();
    profile_retired_ = true;
    CancelColdParent();
    Cancel();
  }

  static std::map<base::UnguessableToken, State*>& BoundWindows() {
    static base::NoDestructor<std::map<base::UnguessableToken, State*>> owners;
    return *owners;
  }

  std::optional<Admission> CurrentAdmission() const {
    if (!EligibleProfile(login_.get()) || !OwnsLoginMapping()) {
      return std::nullopt;
    }
    auto& startup = GetStartupSession();
    const auto profile_key = LoginKey();
    if (startup.VerifiedScope(profile_key) !=
        Scope{identity_.principal, "default"}) {
      return std::nullopt;
    }
    auto authority = startup.SessionAuthority(profile_key);
    auto tag = startup.VerifiedSessionBearerTag(profile_key);
    if (!authority || !tag) {
      return std::nullopt;
    }
    return Admission{*tag, std::move(*authority),
                     settings::EngineRouteRevision()};
  }

  void OnStartupSession(uintptr_t profile_key, bool auth_lost) {
    if (!login_ || profile_key != LoginKey()) {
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
      GetStartupSession().ForgetWorkspaceQueue(key);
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
    if (!EligibleProfile(login_.get()) || cold_parent_retired_ ||
        !OwnsLoginMapping() || !BrowserInitState::From(window_.get()) ||
        BrowserInitState::From(window_.get())->magican_workspace() ||
        GetStartupSession().VerifiedScope(LoginKey())) {
      return;
    }
    const auto revision = settings::EngineRouteRevision();
    if (cold_parent_route_ == revision) {
      return;
    }
    auto alive = base::MakeRefCounted<CustodyLiveness>(std::in_place, true);
    if (StartWorkspaceColdParentGrant(LoginKey(),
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
    if (!OwnsLoginMapping() ||
        BrowserInitState::From(window_.get())->magican_workspace()) {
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
    if (attempt_ != attempt || !attempt->data.load() || !issued ||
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
  const Identity identity_;
  const base::FilePath login_path_;
  base::WeakPtr<Profile> login_;
  std::unique_ptr<ScopedProfileKeepAlive> login_keep_alive_;
  base::ScopedObservation<Profile, ProfileObserver> login_observation_{this};
  base::ScopedObservation<ProfileAttributesStorage,
                          ProfileAttributesStorage::Observer>
      attributes_{this};
  PrefChangeRegistrar mappings_;
  bool profile_retired_ = false;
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
  const auto* init = BrowserInitState::From(&window);
  auto identity = init && !init->magican_workspace()
                      ? init->magican_workspace_restore_identity()
                      : std::nullopt;
  auto login = identity ? RestoreLoginPath(window, *identity) : std::nullopt;
  if (!login) {
    return nullptr;
  }
  return std::unique_ptr<LinuxWorkspaceWindowSession>(
      new LinuxWorkspaceWindowSession(std::make_unique<State>(
          window, std::move(*identity), std::move(*login),
          std::move(on_binding_changed))));
}

LinuxWorkspaceWindowSession::LinuxWorkspaceWindowSession(
    std::unique_ptr<State> state)
    : state_(std::move(state)) {}

LinuxWorkspaceWindowSession::~LinuxWorkspaceWindowSession() = default;

LinuxWorkspaceWindowSession::StudioPreviewReader
LinuxWorkspaceWindowSession::BindStudioPreviewReader(
    const BrowserWindowInterface& window,
    std::string_view project) {
  if (project.empty() || project.size() > 128 ||
      !base::ContainsOnlyChars(
          project,
          "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_")) {
    return {};
  }
  auto* state = State::Find(window);
  if (!state) {
    return {};
  }
  const GURL engine(chrome::kMagicianEngineOrigin);
  return state->BindStudioPreviewReader(
      engine.Resolve(base::StrCat({"/api/magician/v2/vibedev/projects/",
                                   project, "/preview?verify_listener=true"})));
}

LinuxWorkspaceWindowSession::InstalledAppReader
LinuxWorkspaceWindowSession::BindInstalledAppReader(
    const BrowserWindowInterface& window,
    std::string_view installation,
    std::string_view app_route,
    scoped_refptr<CustodyLiveness> document) {
  auto* state = State::Find(window);
  if (!state || !document || !document->data.load() || installation.empty() ||
      installation.size() > 128 ||
      installation.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNO"
                                     "PQRSTUVWXYZ0123456789-_.") !=
          std::string_view::npos ||
      !app_route.starts_with('/') || app_route.size() > 512 ||
      app_route.find_first_not_of("/abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQ"
                                  "RSTUVWXYZ0123456789-_.") !=
          std::string_view::npos) {
    return {};
  }
  const GURL engine(chrome::kMagicianEngineOrigin);
  const auto base_path =
      base::StrCat({"/api/magician/v2/apps/installations/", installation});
  const auto launch_path = base::StrCat({base_path, "/native-launch"});
  const auto view_path = base::StrCat({base_path, "/surfaces", app_route});
  GURL launch = engine.Resolve(launch_path);
  GURL view = engine.Resolve(view_path);
  if (launch.path() != launch_path || view.path() != view_path ||
      !url::Origin::Create(engine).IsSameOriginWith(launch) ||
      !url::Origin::Create(engine).IsSameOriginWith(view)) {
    return {};
  }
  return state->BindInstalledAppReader(std::move(launch), std::move(view),
                                       std::move(document));
}

std::optional<base::UnguessableToken> LinuxWorkspaceWindowSession::CurrentKey(
    const BrowserWindowInterface& window) {
  const auto* state = State::Find(window);
  return state ? std::optional(state->key()) : std::nullopt;
}

WorkspaceQueueAccess LinuxWorkspaceWindowSession::BindStartupQueueAccess(
    const BrowserWindowInterface& window,
    const base::UnguessableToken& expected_key) {
  const auto* state = State::Find(window);
  return state && state->key() == expected_key ? state->BindStartupQueueAccess()
                                               : WorkspaceQueueAccess();
}

bool LinuxWorkspaceWindowSession::StartRead(
    const BrowserWindowInterface& window,
    std::string path,
    base::OnceCallback<void(std::optional<credential::InboundHttp>)> reply) {
  auto* state = State::Find(window);
  return state && state->StartRead(std::move(path), std::move(reply));
}

bool LinuxWorkspaceWindowSession::ReadTapePanel(
    const BrowserWindowInterface& window,
    std::string_view execution,
    base::OnceCallback<void(std::optional<credential::InboundHttp>)> reply) {
  if (execution.empty() || execution.size() > 256 ||
      !base::IsAsciiAlphaNumeric(execution.front()) ||
      !base::ContainsOnlyChars(execution,
                               "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijk"
                               "lmnopqrstuvwxyz-._")) {
    return false;
  }
  auto* state = State::Find(window);
  if (!state) {
    return false;
  }
  const GURL engine(chrome::kMagicianEngineOrigin);
  return state->Read(
      engine.Resolve(base::StrCat(
          {"/api/magician/v3/executions/", execution, "/execution-panel"})),
      std::move(reply));
}

bool LinuxWorkspaceWindowSession::StartTapeBrokerRequest(
    const BrowserWindowInterface& window,
    base::UnguessableToken expected_key,
    std::string path,
    std::string body,
    scoped_refptr<CustodyLiveness> source,
    base::OnceCallback<void(std::optional<credential::InboundHttp>)> reply) {
  constexpr std::string_view prefix = "/api/magician/v3/";
  auto* state = State::Find(window);
  if (!state || state->key() != expected_key || !source ||
      !source->data.load() || path.size() > 4096 || body.size() > 8192 ||
      !path.starts_with(prefix)) {
    return false;
  }
  const GURL engine(chrome::kMagicianEngineOrigin);
  const GURL target = engine.Resolve(path);
  const std::string_view target_path = target.path();
  if (!url::Origin::Create(engine).IsSameOriginWith(target) ||
      target.has_ref() || target.PathForRequestPiece() != path ||
      !target_path.starts_with(prefix)) {
    return false;
  }
  const auto parts = base::SplitStringPiece(
      target_path.substr(prefix.size()), "/",
      base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL);
  const bool page = parts.size() == 5 && parts[0] == "tasks" &&
                    IsTapeBranchId(parts[1]) && parts[2] == "executions" &&
                    IsTapeBranchId(parts[3]) && parts[4] == "tape" &&
                    body.empty();
  const bool frame_or_keep = parts.size() == 4 && parts[0] == "executions" &&
                             IsTapeBranchId(parts[1]) && parts[2] == "tape" &&
                             IsTapeBranchId(parts[3]) && !target.has_query() &&
                             (body.empty() || parts[3] == "keep-as-routine");
  if (!page && !frame_or_keep) {
    return false;
  }
  const bool encode_frame = frame_or_keep && body.empty();
  return state->RequestTape(target, std::move(body), std::move(source),
                            std::move(reply), encode_frame);
}

bool LinuxWorkspaceWindowSession::StartTapeBranch(
    const BrowserWindowInterface& window,
    std::string_view execution,
    std::string_view observation,
    std::string body,
    scoped_refptr<CustodyLiveness> source,
    base::OnceCallback<void(std::optional<credential::InboundHttp>)> reply) {
  const auto path = TapeBranchPath(execution, observation);
  auto* state = State::Find(window);
  if (path.empty() || body.empty() || body.size() > 8192 || !source || !state) {
    return false;
  }
  return state->RequestTape(GURL(chrome::kMagicianEngineOrigin).Resolve(path),
                            std::move(body), std::move(source),
                            std::move(reply));
}

bool StartLinuxPersonalTapeBranch(
    BrowserWindowInterface& window,
    uint64_t route_revision,
    std::string_view execution,
    std::string_view observation,
    std::string body,
    scoped_refptr<CustodyLiveness> source,
    base::OnceCallback<void(std::optional<credential::InboundHttp>)> reply) {
  const auto path = TapeBranchPath(execution, observation);
  if (path.empty() || body.empty() || body.size() > 8192 || !source ||
      !PersonalLookWindow(window) || !EligibleProfile(window.GetProfile()) ||
      window.IsDeleteScheduled() || !NativeRouteMatches(route_revision)) {
    return false;
  }
  auto& startup = GetStartupSession();
  const auto key = reinterpret_cast<uintptr_t>(window.GetProfile());
  const auto scope = startup.VerifiedScope(key);
  const auto tag = startup.VerifiedSessionBearerTag(key);
  if (!scope || !tag) {
    return false;
  }
  return base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      base::BindOnce(
          [](BearerTag tag, uint64_t route_revision, GURL target,
             std::string body, scoped_refptr<CustodyLiveness> source) {
            const auto live = [&] {
              return source->data.load() && NativeRouteMatches(route_revision);
            };
            if (!live()) {
              return std::optional<credential::InboundHttp>();
            }
            auto bearer = ReadParentBearer(tag);
            if (!bearer) {
              return std::optional<credential::InboundHttp>();
            }
            auto reply =
                SendScopedRequest(*bearer, target, live, std::move(body));
            std::ranges::fill(*bearer, '\0');
            return reply;
          },
          *tag, route_revision,
          GURL(chrome::kMagicianEngineOrigin).Resolve(path), std::move(body),
          std::move(source)),
      std::move(reply));
}

bool ReadLinuxPrincipalLook(
    BrowserWindowInterface& window,
    base::OnceCallback<void(std::optional<std::string>)> reply) {
  const uint64_t revision = settings::EngineRouteRevision();
  if (!EligibleProfile(window.GetProfile()) || window.IsDeleteScheduled() ||
      !NativeRouteMatches(revision)) {
    return false;
  }
  if (const auto key = LinuxWorkspaceWindowSession::CurrentKey(window)) {
    return LinuxWorkspaceWindowSession::StartRead(
        window, kPrincipalLookPath,
        base::BindOnce(
            [](base::WeakPtr<BrowserWindowInterface> window,
               base::UnguessableToken expected_key, uint64_t revision,
               base::OnceCallback<void(std::optional<std::string>)> reply,
               std::optional<credential::InboundHttp> response) {
              const bool current = window && NativeRouteMatches(revision) &&
                                   LinuxWorkspaceWindowSession::CurrentKey(
                                       *window) == expected_key;
              std::move(reply).Run(current ? ParseLook(response)
                                           : std::nullopt);
            },
            window.GetWeakPtr(), *key, revision, std::move(reply)));
  }
  if (!PersonalLookWindow(window)) {
    return false;
  }
  auto& startup = GetStartupSession();
  const auto profile_key = reinterpret_cast<uintptr_t>(window.GetProfile());
  const auto scope = startup.VerifiedScope(profile_key);
  const auto tag = startup.VerifiedSessionBearerTag(profile_key);
  const auto authority = startup.SessionAuthority(profile_key);
  if (!scope || scope->workspace != "default" || !tag || !authority) {
    return false;
  }
  return base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
      base::BindOnce(&ReadPersonalLook, *tag, revision),
      base::BindOnce(
          [](base::WeakPtr<BrowserWindowInterface> window, Scope scope,
             BearerTag tag, std::string authority, uint64_t revision,
             base::OnceCallback<void(std::optional<std::string>)> reply,
             std::optional<std::string> look) {
            if (!window || window->IsDeleteScheduled() ||
                !EligibleProfile(window->GetProfile()) ||
                !PersonalLookWindow(*window) || !NativeRouteMatches(revision)) {
              std::move(reply).Run(std::nullopt);
              return;
            }
            const auto profile_key =
                reinterpret_cast<uintptr_t>(window->GetProfile());
            auto& startup = GetStartupSession();
            const bool current =
                startup.VerifiedScope(profile_key) == scope &&
                startup.SessionAuthority(profile_key) == authority &&
                startup.MatchesSessionBearerTag(profile_key, tag);
            std::move(reply).Run(current ? std::move(look) : std::nullopt);
          },
          window.GetWeakPtr(), *scope, *tag, *authority, revision,
          std::move(reply)));
}

void LinuxWorkspaceWindowSession::OpenDedicatedWindow(
    BrowserWindowInterface& source,
    std::string workspace,
    std::string sign_in_set,
    std::string generation,
    base::RepeatingCallback<bool()> source_current,
    base::OnceCallback<void(bool)> reply) {
  const auto* init = BrowserInitState::From(&source);
  auto* profile = source.GetProfile();
  const auto key = reinterpret_cast<uintptr_t>(profile);
  auto& startup = GetStartupSession();
  const auto scope = startup.VerifiedScope(key);
  auto tag = startup.VerifiedSessionBearerTag(key);
  auto authority = startup.SessionAuthority(key);
  const auto route_revision = settings::EngineRouteRevision();
  const auto is_slug = [](std::string_view id) {
    return !id.empty() && id.size() <= 32 &&
           base::ContainsOnlyChars(id,
                                   "abcdefghijklmnopqrstuvwxyz0123456789_-");
  };
  if (!base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces) ||
      !init || init->RequiresMagicanWorkspaceSession() ||
      !EligibleProfile(profile) || !scope || scope->workspace != "default" ||
      !is_slug(scope->principal) || !tag || !authority || !is_slug(workspace) ||
      sign_in_set.empty() || sign_in_set == "personal" ||
      sign_in_set.size() > 128 ||
      !base::ContainsOnlyChars(
          sign_in_set,
          "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") ||
      generation.empty() || generation.size() > 64 ||
      !std::ranges::all_of(generation,
                           [](char c) { return base::IsAsciiPrintable(c); }) ||
      !source_current || !source_current.Run()) {
    std::move(reply).Run(false);
    return;
  }

  DedicatedLaunch launch{{scope->principal, std::move(workspace),
                          std::move(sign_in_set), std::move(generation)},
                         profile->GetWeakPtr(),
                         {*tag, std::move(*authority), route_revision},
                         std::move(source_current)};
  static base::NoDestructor<std::set<std::string>> pending_sets;
  const auto set_key = launch.Key();
  if (!pending_sets->insert(set_key).second) {
    std::move(reply).Run(false);
    return;
  }
  base::ScopedClosureRunner release(base::BindOnce(
      [](std::string key) { pending_sets->erase(key); }, set_key));
  auto verify = base::BindOnce(
      &Mint, launch.identity, launch.admission,
      base::MakeRefCounted<CustodyLiveness>(std::in_place, true));
  auto [ready, unavailable] = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          std::move(verify),
          base::BindOnce(&PrepareDedicatedProfile, std::move(launch),
                         std::move(release), std::move(ready)))) {
    std::move(unavailable).Run(false);
  }
}

}  // namespace magican::startup
