// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/profiles/magican_workspace_switcher.h"

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profiles_state.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/base_window.h"
#include "ui/events/event_constants.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "url/gurl.h"

namespace magican {
namespace {

using startup::WorkspaceRoster;
using startup::WorkspaceRow;

bool IsEligibleProfile(Profile* profile) {
  return profile && profile->IsRegularProfile() &&
         !profile->IsEnterpriseIsolatedModeProfile() &&
         !profile->ShutdownStarted() &&
         GetBrowserWindowCreationStatusForProfile(*profile) ==
             BrowserWindowInterface::CreationStatus::kOk;
}

// A roster read through the login credential still belongs to the window
// that asked for it. Tagged and pending-restore windows never fall back to
// the Chromium profile's unrelated login.
bool CanUseWorkspaceRoster(BrowserWindowInterface& source,
                           const WorkspaceRoster& roster,
                           const startup::WorkspaceWindowSession* session) {
  if (source.IsDeleteScheduled() || !WorkspaceSwitcherEnabled(source) ||
      !startup::IsWorkspaceRosterEpochCurrent(roster)) {
    return false;
  }
  if (!session) {
    return !startup::RequiresWorkspaceWindowSession(source) &&
           roster.login_owner.path == source.GetProfile()->GetPath() &&
           roster.login_scope.workspace == "default";
  }
  const auto& enrolled = session->roster();
  const auto& workspace = session->workspace();
  const auto row =
      std::ranges::find(roster.rows, workspace.id, &WorkspaceRow::id);
  return enrolled.login_owner.path == roster.login_owner.path &&
         enrolled.login_scope.principal == roster.login_scope.principal &&
         enrolled.engine == roster.engine &&
         enrolled.route_revision == roster.route_revision &&
         row != roster.rows.end() && row->sign_in_set == workspace.sign_in_set &&
         row->generation == workspace.generation;
}

using TargetKey = std::pair<std::string, std::string>;
auto& PendingTargets() {
  static base::NoDestructor<std::set<TargetKey>> targets;
  return *targets;
}

auto& PendingSignInProfiles() {
  using Callbacks = std::vector<base::OnceCallback<void(Profile*)>>;
  static base::NoDestructor<std::map<std::string, Callbacks>> profiles;
  return *profiles;
}

auto& WindowCloseSubscriptions() {
  static base::NoDestructor<
      std::map<base::UnguessableToken, base::CallbackListSubscription>>
      subscriptions;
  return *subscriptions;
}

void DetachWindow(const base::UnguessableToken& key, BrowserWindowInterface*) {
  startup::ForgetWorkspaceWindowSession(key);
  WindowCloseSubscriptions().erase(key);
}

bool ProfileDirectoryAvailable(const base::DictValue& mappings,
                               std::string_view key,
                               std::string_view directory) {
  if (const auto* existing = mappings.Find(key);
      existing &&
      (!existing->is_string() || existing->GetString() != directory)) {
    return false;
  }
  return std::ranges::none_of(mappings, [&](const auto& entry) {
    return entry.first != key && entry.second.is_string() &&
           entry.second.GetString() == directory;
  });
}

bool MatchesCurrentWorkspaceProfile(Profile* profile,
                                    const WorkspaceRoster& roster,
                                    const WorkspaceRow& workspace) {
  if (!IsEligibleProfile(profile) || !g_browser_process ||
      !g_browser_process->local_state() ||
      !g_browser_process->profile_manager()) {
    return false;
  }
  auto* manager = g_browser_process->profile_manager();
  const auto& path = profile->GetPath();
  const bool personal = workspace.sign_in_set == "personal";
  const bool dedicated_set = !personal;
  if (path.DirName() != manager->user_data_dir() ||
      (personal && path != roster.login_owner.path)) {
    return false;
  }
  const auto* attributes =
      manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path);
  if (!attributes || attributes->IsSigninRequired() ||
      attributes->IsMagicanSignInSet() != dedicated_set) {
    return false;
  }
  const auto& mappings = g_browser_process->local_state()->GetDict(
      prefs::kMagicanWorkspaceProfiles);
  const auto key =
      base::StrCat({roster.login_scope.principal, "/", workspace.sign_in_set});
  return mappings.contains(key) &&
         ProfileDirectoryAvailable(mappings, key,
                                   path.BaseName().AsUTF8Unsafe());
}

bool FocusOpenWorkspace(const WorkspaceRoster& roster,
                        const WorkspaceRow& target) {
  BrowserWindowInterface* candidate = nullptr;
  GlobalBrowserCollection::GetInstance()->ForEach(
      [&](BrowserWindowInterface* browser) {
        auto session = startup::WorkspaceSessionForWindow(*browser);
        if (session &&
            session->roster().login_owner.path == roster.login_owner.path &&
            session->roster().route_revision == roster.route_revision &&
            session->roster().login_scope.principal ==
                roster.login_scope.principal &&
            session->workspace().id == target.id &&
            session->workspace().sign_in_set == target.sign_in_set &&
            session->workspace().generation == target.generation &&
            MatchesCurrentWorkspaceProfile(browser->GetProfile(), roster,
                                           target) &&
            !browser->IsDeleteScheduled() && browser->GetWindow()) {
          candidate = browser;
          return false;
        }
        return true;
      },
      BrowserCollection::Order::kActivation);
  if (!candidate) {
    return false;
  }
  candidate->GetWindow()->Show();
  candidate->GetWindow()->Activate();
  return true;
}

using RestoreIdentity = BrowserInitState::MagicanWorkspaceRestoreIdentity;

BrowserWindowCreateParams::MagicanWorkspaceBinding BindingForSession(
    const startup::WorkspaceWindowSession& session) {
  const auto& workspace = session.workspace();
  return {session.roster().login_scope.principal, workspace.id,
          workspace.sign_in_set, workspace.color_rgb, workspace.generation};
}

std::optional<base::FilePath> MappedSignInProfile(
    const base::DictValue& mappings,
    std::string_view key,
    const base::FilePath& profile_root) {
  const auto* directory = mappings.FindString(key);
  if (!directory || std::ranges::any_of(mappings, [&](const auto& entry) {
        return entry.first != key && entry.second.is_string() &&
               entry.second.GetString() == *directory;
      })) {
    return std::nullopt;
  }
  const auto name = base::FilePath::FromUTF8Unsafe(*directory);
  if (name.empty() || name != name.BaseName() || name.ReferencesParent() ||
      name == base::FilePath(FILE_PATH_LITERAL("."))) {
    return std::nullopt;
  }
  return profile_root.Append(name);
}

std::optional<base::FilePath> RestoreLoginProfileFor(
    BrowserWindowInterface& browser,
    const RestoreIdentity& identity) {
  if (!g_browser_process || !g_browser_process->local_state() ||
      !g_browser_process->profile_manager()) {
    return std::nullopt;
  }
  auto* manager = g_browser_process->profile_manager();
  const auto& mappings = g_browser_process->local_state()->GetDict(
      prefs::kMagicanWorkspaceProfiles);
  const auto target = MappedSignInProfile(
      mappings, base::StrCat({identity.principal, "/", identity.sign_in_set_id}),
      manager->user_data_dir());
  const auto parent = MappedSignInProfile(
      mappings, base::StrCat({identity.principal, "/personal"}),
      manager->user_data_dir());
  if (!target || *target != browser.GetProfile()->GetPath() || !parent) {
    return std::nullopt;
  }
  auto& storage = manager->GetProfileAttributesStorage();
  const auto* parent_entry = storage.GetProfileAttributesWithPath(*parent);
  const auto* target_entry = storage.GetProfileAttributesWithPath(*target);
  const bool dedicated_set = identity.sign_in_set_id != "personal";
  if (!parent_entry || parent_entry->IsMagicanSignInSet() ||
      parent_entry->IsSigninRequired() || !target_entry ||
      target_entry->IsSigninRequired() ||
      target_entry->IsMagicanSignInSet() != dedicated_set) {
    return std::nullopt;
  }
  return parent;
}

void RememberRestoreLoginProfile(const WorkspaceRoster& roster) {
  if (!g_browser_process || !g_browser_process->local_state() ||
      !g_browser_process->profile_manager()) {
    return;
  }
  auto* manager = g_browser_process->profile_manager();
  const auto& parent = roster.login_owner.path;
  auto* entry = manager->GetProfileAttributesStorage()
                    .GetProfileAttributesWithPath(parent);
  const auto row =
      std::ranges::find(roster.rows, roster.login_scope.workspace,
                        &WorkspaceRow::id);
  if (parent.DirName() != manager->user_data_dir() || !entry ||
      entry->IsMagicanSignInSet() || entry->IsSigninRequired() ||
      row == roster.rows.end() || row->sign_in_set != "personal") {
    return;
  }
  auto* local_state = g_browser_process->local_state();
  const auto& mappings = local_state->GetDict(prefs::kMagicanWorkspaceProfiles);
  const auto key = base::StrCat({roster.login_scope.principal, "/personal"});
  const auto directory = parent.BaseName().AsUTF8Unsafe();
  if (mappings.contains(key) ||
      std::ranges::any_of(mappings, [&](const auto& mapping) {
        return mapping.second.is_string() &&
               mapping.second.GetString() == directory;
      })) {
    return;
  }
  ScopedDictPrefUpdate update(local_state, prefs::kMagicanWorkspaceProfiles);
  update->Set(key, directory);
}

void CreateWorkspaceWindow(
    BrowserWindowInterface& source,
    Profile& profile,
    std::string workspace_hint,
    scoped_refptr<startup::WorkspaceWindowSession> session,
    base::ScopedClosureRunner finish) {
  BrowserWindowCreateParams params(profile, /*from_user_gesture=*/true);
  params.should_trigger_session_restore = false;
  params.magican_workspace_restore_hint = std::move(workspace_hint);
  base::UnguessableToken key;
  if (session) {
    RememberRestoreLoginProfile(session->roster());
    params.magican_workspace = BindingForSession(*session);
    key = startup::RegisterWorkspaceWindowSession(profile.GetPath(),
                                                  std::move(session));
    params.magican_workspace_session_key = key;
  } else if (const auto* init = BrowserInitState::From(&source);
             init && source.GetProfile() == &profile &&
             init->magican_workspace_restore_hint() ==
                 params.magican_workspace_restore_hint) {
    params.magican_workspace_restore_reference =
        init->magican_workspace_restore_reference();
  }
  CreateBrowserWindow(
      std::move(params),
      base::BindOnce(
          [](base::WeakPtr<BrowserWindowInterface> source,
             base::UnguessableToken key, base::ScopedClosureRunner finish,
             BrowserWindowInterface* browser) {
            const bool has_session = !key.is_empty();
            auto issued = has_session && browser
                              ? startup::WorkspaceSessionForWindow(*browser)
                              : nullptr;
            if (!browser || !source || source->IsDeleteScheduled() ||
                (has_session &&
                 (!issued || !MatchesCurrentWorkspaceProfile(
                                 browser->GetProfile(), issued->roster(),
                                 issued->workspace())))) {
              if (has_session) {
                startup::ForgetWorkspaceWindowSession(key);
              }
              if (browser && browser->GetWindow()) {
                browser->GetWindow()->Close();
              }
              return;
            }
            if (has_session) {
              WindowCloseSubscriptions().emplace(
                  key, browser->RegisterBrowserDidClose(
                           base::BindRepeating(&DetachWindow, key)));
            }
            if (browser->GetTabStripModel()->empty()) {
              chrome::AddTabAt(browser, GURL("about:blank"), -1,
                               /*foreground=*/true);
            }
            browser->GetWindow()->Show();
            browser->GetWindow()->Activate();
          },
          source.GetWeakPtr(), key, std::move(finish)));
}

void FinishWorkspaceLaunch(
    base::WeakPtr<BrowserWindowInterface> source,
    base::FilePath target_path,
    base::ScopedClosureRunner finish,
    scoped_refptr<startup::WorkspaceWindowSession> session) {
  if (!source || source->IsDeleteScheduled() || !session ||
      !session->current() || !g_browser_process ||
      !g_browser_process->profile_manager()) {
    return;
  }
  auto* profile =
      g_browser_process->profile_manager()->GetProfileByPath(target_path);
  if (!MatchesCurrentWorkspaceProfile(profile, session->roster(),
                                      session->workspace()) ||
      FocusOpenWorkspace(session->roster(), session->workspace())) {
    return;
  }
  CreateWorkspaceWindow(*source, *profile, std::string(), std::move(session),
                        std::move(finish));
}

void FinishNewWorkspaceWindow(
    base::WeakPtr<BrowserWindowInterface> source,
    scoped_refptr<startup::WorkspaceWindowSession> source_session,
    std::string workspace_hint,
    scoped_refptr<startup::WorkspaceWindowSession> issued_session) {
  if (!source || source->IsDeleteScheduled() ||
      !IsEligibleProfile(source->GetProfile())) {
    return;
  }
  if (startup::WorkspaceSessionForWindow(*source) != source_session ||
      (issued_session &&
       (!issued_session->current() ||
        !MatchesCurrentWorkspaceProfile(source->GetProfile(),
                                        issued_session->roster(),
                                        issued_session->workspace())))) {
    issued_session.reset();
  }
  CreateWorkspaceWindow(*source, *source->GetProfile(),
                        std::move(workspace_hint), std::move(issued_session),
                        base::ScopedClosureRunner());
}

void OnProfileReady(base::WeakPtr<BrowserWindowInterface> source,
                    WorkspaceRoster roster,
                    std::string workspace_id,
                    base::FilePath expected_path,
                    base::ScopedClosureRunner finish,
                    Profile* profile) {
  const auto row =
      std::ranges::find(roster.rows, workspace_id, &WorkspaceRow::id);
  if (!source || source->IsDeleteScheduled() || !roster.ticket.current() ||
      row == roster.rows.end() ||
      !MatchesCurrentWorkspaceProfile(profile, roster, *row) ||
      expected_path != profile->GetPath()) {
    return;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      base::BindOnce(
          [](WorkspaceRoster roster, std::string workspace_id) {
            return startup::MintWorkspaceWindowSession(std::move(roster),
                                                       workspace_id);
          },
          std::move(roster), std::move(workspace_id)),
      base::BindOnce(&FinishWorkspaceLaunch, source, std::move(expected_path),
                     std::move(finish)));
}

void NotifySignInProfileReady(const std::string& key, Profile* profile) {
  auto subscribers = PendingSignInProfiles().extract(key);
  if (subscribers.empty()) {
    return;
  }
  for (auto& subscriber : subscribers.mapped()) {
    std::move(subscriber).Run(profile);
  }
}

void StoreNewSignInProfile(std::string key,
                           base::FilePath path,
                           Profile* profile) {
  if (!IsEligibleProfile(profile) || profile->GetPath() != path ||
      !g_browser_process || !g_browser_process->local_state() ||
      !g_browser_process->profile_manager()) {
    NotifySignInProfileReady(key, nullptr);
    return;
  }
  auto* local_state = g_browser_process->local_state();
  auto* entry = g_browser_process->profile_manager()
                    ->GetProfileAttributesStorage()
                    .GetProfileAttributesWithPath(path);
  const auto directory = path.BaseName().AsUTF8Unsafe();
  if (!entry || entry->IsSigninRequired() ||
      !ProfileDirectoryAvailable(
          local_state->GetDict(prefs::kMagicanWorkspaceProfiles), key,
          directory)) {
    NotifySignInProfileReady(key, nullptr);
    return;
  }
  entry->SetIsMagicanSignInSet();
  {
    ScopedDictPrefUpdate mappings(local_state,
                                  prefs::kMagicanWorkspaceProfiles);
    mappings->Set(key, directory);
  }
  // Record the mapping before exposing the profile to site sign-ins.
  local_state->CommitPendingWrite(base::BindOnce(
      [](std::string key, base::FilePath path) {
        auto* manager =
            g_browser_process ? g_browser_process->profile_manager() : nullptr;
        NotifySignInProfileReady(
            key, manager ? manager->GetProfileByPath(path) : nullptr);
      },
      std::move(key), std::move(path)));
}

void ResolveSignInProfile(BrowserWindowInterface& source,
                          WorkspaceRoster roster,
                          WorkspaceRow target,
                          base::ScopedClosureRunner finish) {
  if (!g_browser_process || !g_browser_process->local_state()) {
    return;
  }
  auto* manager = g_browser_process->profile_manager();
  if (!manager) {
    return;
  }
  auto& attributes = manager->GetProfileAttributesStorage();
  auto* local_state = g_browser_process->local_state();
  const auto& mappings = local_state->GetDict(prefs::kMagicanWorkspaceProfiles);
  const auto key =
      base::StrCat({roster.login_scope.principal, "/", target.sign_in_set});
  const auto* existing = mappings.FindString(key);
  if (auto creating_profile = PendingSignInProfiles().find(key);
      creating_profile != PendingSignInProfiles().end()) {
    creating_profile->second.push_back(base::BindOnce(
        [](base::WeakPtr<BrowserWindowInterface> source, WorkspaceRoster roster,
           std::string workspace_id, base::ScopedClosureRunner finish,
           Profile* profile) {
          if (profile) {
            OnProfileReady(source, std::move(roster), std::move(workspace_id),
                           profile->GetPath(), std::move(finish), profile);
          }
        },
        source.GetWeakPtr(), std::move(roster), target.id, std::move(finish)));
    return;
  }
  base::FilePath path;
  bool creating = false;
  if (target.sign_in_set == "personal") {
    const auto logged_in = std::ranges::find(
        roster.rows, roster.login_scope.workspace, &WorkspaceRow::id);
    if (logged_in == roster.rows.end() ||
        logged_in->sign_in_set != "personal") {
      return;
    }
    path = roster.login_owner.path;
    if (existing && *existing != path.BaseName().AsUTF8Unsafe()) {
      return;
    }
  } else if (existing) {
    const auto name = base::FilePath::FromUTF8Unsafe(*existing);
    if (name.empty() || name != name.BaseName() || name.ReferencesParent() ||
        name == base::FilePath(FILE_PATH_LITERAL("."))) {
      return;
    }
    path = manager->user_data_dir().Append(name);
    auto* entry = attributes.GetProfileAttributesWithPath(path);
    if (!entry || !entry->IsMagicanSignInSet() || entry->IsSigninRequired()) {
      return;
    }
  } else {
    if (!profiles::IsProfileCreationAllowed()) {
      return;
    }
    path = manager->GenerateNextProfileDirectoryPath();
    creating = true;
  }
  if (path.DirName() != manager->user_data_dir() ||
      !ProfileDirectoryAvailable(mappings, key, path.BaseName().AsUTF8Unsafe())) {
    return;
  }
  const auto source_window = source.GetWeakPtr();
  auto callback =
      base::BindOnce(&OnProfileReady, source_window, std::move(roster),
                     target.id, path, std::move(finish));
  if (creating) {
    PendingSignInProfiles()[key].push_back(std::move(callback));
    manager->CreateProfileAsync(
        path, base::BindOnce(&StoreNewSignInProfile, key, path));
    return;
  }
  auto* entry = attributes.GetProfileAttributesWithPath(path);
  if (!entry || entry->IsSigninRequired() ||
      (target.sign_in_set == "personal" && entry->IsMagicanSignInSet())) {
    return;
  }
  if (!existing) {
    ScopedDictPrefUpdate update(local_state, prefs::kMagicanWorkspaceProfiles);
    update->Set(key, path.BaseName().AsUTF8Unsafe());
  }
  manager->LoadProfileByPath(path, /*incognito=*/false, std::move(callback));
}

using RestoreOutcome =
    base::expected<scoped_refptr<startup::WorkspaceWindowSession>,
                   startup::WorkspaceRestoreReadError>;

struct PendingWorkspaceRestore {
  base::WeakPtr<BrowserWindowInterface> window;
  RestoreIdentity identity;
  startup::CustodyOwner owner;
  startup::CustodyTicket ticket;
  uint64_t route_revision;
  base::OnceClosure on_restored;
  size_t next_retry = 0;
};

bool CanRestoreWorkspace(const PendingWorkspaceRestore& request) {
  auto* window = request.window.get();
  if (!window || window->IsDeleteScheduled() ||
      !WorkspaceSwitcherEnabled(*window) || !request.ticket.current() ||
      settings::EngineRouteRevision() != request.route_revision) {
    return false;
  }
  const auto* init = BrowserInitState::From(window);
  return init && !init->magican_workspace() &&
         init->magican_workspace_restore_identity() == request.identity &&
         RestoreLoginProfileFor(*window, request.identity) ==
             request.owner.path;
}

RestoreOutcome ReadRestoreSession(startup::CustodyOwner owner,
                                  startup::CustodyTicket ticket,
                                  uint64_t route_revision,
                                  RestoreIdentity identity) {
  auto roster = startup::ReadWorkspaceRosterForRestore(
      std::move(owner), std::move(ticket), route_revision);
  if (!roster) {
    return base::unexpected(roster.error());
  }
  const auto row =
      std::ranges::find(roster->rows, identity.workspace_id, &WorkspaceRow::id);
  if (roster->login_scope.principal != identity.principal ||
      row == roster->rows.end() || row->sign_in_set != identity.sign_in_set_id ||
      row->generation != identity.generation) {
    return base::unexpected(startup::WorkspaceRestoreReadError::kRefused);
  }
  // Retry only the read. A failed mint might already have created a child
  // session, so an uncertain mutation does not loop.
  auto session = startup::MintWorkspaceWindowSession(std::move(*roster),
                                                       identity.workspace_id);
  if (!session) {
    return base::unexpected(startup::WorkspaceRestoreReadError::kRefused);
  }
  return session;
}

void TryRestoreWorkspace(std::unique_ptr<PendingWorkspaceRestore> request);

void FinishRestoreWorkspace(std::unique_ptr<PendingWorkspaceRestore> request,
                            RestoreOutcome outcome) {
  if (!CanRestoreWorkspace(*request)) {
    return;
  }
  if (!outcome.has_value()) {
    constexpr std::array kRetryDelays = {
        base::Seconds(1), base::Seconds(2), base::Seconds(4), base::Seconds(8)};
    if (outcome.error() ==
            startup::WorkspaceRestoreReadError::kEngineUnreachable &&
        request->next_retry < kRetryDelays.size()) {
      const auto delay = kRetryDelays[request->next_retry++];
      base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE, base::BindOnce(&TryRestoreWorkspace, std::move(request)),
          delay);
    }
    return;
  }
  auto session = std::move(*outcome);
  if (!session->current()) {
    return;
  }
  auto& window = request->window;
  auto* init = BrowserInitState::From(window.get());
  const auto binding = BindingForSession(*session);
  const auto key = startup::RegisterWorkspaceWindowSession(
      window->GetProfile()->GetPath(), std::move(session));
  if (!init->AdoptRestoredMagicanWorkspace(binding, key)) {
    startup::ForgetWorkspaceWindowSession(key);
    return;
  }
  WindowCloseSubscriptions().emplace(
      key, window->RegisterBrowserDidClose(
               base::BindRepeating(&DetachWindow, key)));
  std::vector<base::WeakPtr<content::WebContents>> tabs;
  auto* strip = window->GetTabStripModel();
  for (int i = 0; i < strip->count(); ++i) {
    auto* tab = strip->GetWebContentsAt(i);
    if (chrome::IsPackagedMagicanUiUrl(tab->GetLastCommittedURL())) {
      tabs.push_back(tab->GetWeakPtr());
    }
  }
  // Refresh the current packaged documents after their new native session is
  // attached. Leave pending navigation and ordinary website tabs alone.
  for (const auto& contents : tabs) {
    if (!window || window->IsDeleteScheduled() || !contents ||
        window->GetTabStripModel()->GetIndexOfWebContents(contents.get()) ==
            TabStripModel::kNoTab ||
        !chrome::IsPackagedMagicanUiUrl(contents->GetLastCommittedURL()) ||
        contents->GetController().GetPendingEntry()) {
      continue;
    }
    contents->GetController().Reload(content::ReloadType::NORMAL,
                                     /*check_for_repost=*/true);
  }
  std::move(request->on_restored).Run();
}

void TryRestoreWorkspace(std::unique_ptr<PendingWorkspaceRestore> request) {
  if (!CanRestoreWorkspace(*request)) {
    return;
  }
  auto read = base::BindOnce(&ReadRestoreSession, request->owner,
                             request->ticket, request->route_revision,
                             request->identity);
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      std::move(read),
      base::BindOnce(&FinishRestoreWorkspace, std::move(request)));
}

}  // namespace

bool WorkspaceSwitcherEnabled(BrowserWindowInterface& browser) {
  return base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces) &&
         browser.GetType() == BrowserWindowInterface::TYPE_NORMAL &&
         IsEligibleProfile(browser.GetProfile());
}

bool OpenNewWorkspaceWindow(BrowserWindowInterface& source) {
  if (source.GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      !startup::RequiresWorkspaceWindowSession(source)) {
    return false;
  }
  if (source.IsDeleteScheduled() || !IsEligibleProfile(source.GetProfile())) {
    return true;
  }
  std::string hint =
      BrowserInitState::From(&source)->magican_workspace_restore_hint();
  auto session = WorkspaceSwitcherEnabled(source)
                     ? startup::WorkspaceSessionForWindow(source)
                     : nullptr;
  if (!session) {
    // Keep browsing in the same sign-in profile. The hint does not grant
    // an app document permission to use the profile's fallback session.
    CreateWorkspaceWindow(source, *source.GetProfile(), std::move(hint),
                          nullptr, base::ScopedClosureRunner());
    return true;
  }

  auto roster = session->roster();
  std::string workspace_id = session->workspace().id;
  auto source_window = source.GetWeakPtr();
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(
              [](WorkspaceRoster roster, std::string workspace_id) {
                return startup::MintWorkspaceWindowSession(std::move(roster),
                                                           workspace_id);
              },
              std::move(roster), std::move(workspace_id)),
          base::BindOnce(&FinishNewWorkspaceWindow, source_window, session,
                         hint))) {
    // The verified hint is still safe for a browsing-only window.
    FinishNewWorkspaceWindow(source_window, std::move(session),
                             std::move(hint), nullptr);
  }
  return true;
}

void RestoreWorkspaceWindow(BrowserWindowInterface& browser,
                            base::OnceClosure on_restored) {
  const auto* init = BrowserInitState::From(&browser);
  const auto identity = init ? init->magican_workspace_restore_identity()
                             : std::nullopt;
  if (!identity || init->magican_workspace() ||
      !WorkspaceSwitcherEnabled(browser) || browser.IsDeleteScheduled()) {
    return;
  }
  const auto parent = RestoreLoginProfileFor(browser, *identity);
  if (!parent) {
    return;
  }
  auto owner = startup::MakeCustodyOwner(*parent);
  auto ticket = startup::ObserveCustody(owner);
  TryRestoreWorkspace(std::make_unique<PendingWorkspaceRestore>(
      PendingWorkspaceRestore{browser.GetWeakPtr(), *identity,
                              std::move(owner), std::move(ticket),
                              settings::EngineRouteRevision(),
                              std::move(on_restored)}));
}

void ReadWorkspaceMenu(
    BrowserWindowInterface& browser,
    base::OnceCallback<void(std::optional<WorkspaceRoster>)> callback) {
  if (!WorkspaceSwitcherEnabled(browser) || browser.IsDeleteScheduled()) {
    std::move(callback).Run(std::nullopt);
    return;
  }
  auto session = startup::WorkspaceSessionForWindow(browser);
  if (!session && startup::RequiresWorkspaceWindowSession(browser)) {
    std::move(callback).Run(std::nullopt);
    return;
  }
  auto owner = session
                   ? session->roster().login_owner
                   : startup::MakeCustodyOwner(browser.GetProfile()->GetPath());
  auto ticket =
      session ? session->roster().ticket : startup::ObserveCustody(owner);
  auto [task_reply, refused_reply] =
      base::SplitOnceCallback(std::move(callback));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&startup::ReadWorkspaceRoster, std::move(owner),
                         std::move(ticket)),
          base::BindOnce(
              [](base::WeakPtr<BrowserWindowInterface> window,
                 scoped_refptr<startup::WorkspaceWindowSession> session,
                 base::OnceCallback<void(std::optional<WorkspaceRoster>)> reply,
                 std::optional<WorkspaceRoster> roster) {
                if (!window || !roster ||
                    startup::WorkspaceSessionForWindow(*window) != session ||
                    !CanUseWorkspaceRoster(*window, *roster, session.get())) {
                  std::move(reply).Run(std::nullopt);
                  return;
                }
                std::move(reply).Run(std::move(roster));
              },
              browser.GetWeakPtr(), std::move(session),
              std::move(task_reply)))) {
    std::move(refused_reply).Run(std::nullopt);
  }
}

void ActivateWorkspace(BrowserWindowInterface& source,
                       WorkspaceRoster roster,
                       std::string workspace_id) {
  const auto session = startup::WorkspaceSessionForWindow(source);
  if (!CanUseWorkspaceRoster(source, roster, session.get())) {
    return;
  }
  const auto row =
      std::ranges::find(roster.rows, workspace_id, &WorkspaceRow::id);
  if (row == roster.rows.end() || FocusOpenWorkspace(roster, *row)) {
    return;
  }
  const TargetKey key{roster.login_scope.principal, workspace_id};
  if (!PendingTargets().insert(key).second) {
    return;
  }
  WorkspaceRow target = *row;
  ResolveSignInProfile(
      source, std::move(roster), std::move(target),
      base::ScopedClosureRunner(base::BindOnce(
          [](TargetKey key) { PendingTargets().erase(key); }, key)));
}

bool HandleWorkspaceAccelerator(BrowserWindowInterface& browser,
                                const ui::Accelerator& accelerator) {
  const auto key = accelerator.key_code();
  if (accelerator.modifiers() != ui::EF_CONTROL_DOWN || key < ui::VKEY_1 ||
      key > ui::VKEY_9 || !WorkspaceSwitcherEnabled(browser)) {
    return false;
  }
  if (!accelerator.IsRepeat()) {
    ReadWorkspaceMenu(
        browser,
        base::BindOnce(
            [](base::WeakPtr<BrowserWindowInterface> window, size_t index,
               std::optional<WorkspaceRoster> roster) {
              if (!window || !roster || index >= roster->rows.size()) {
                return;
              }
              std::string id = roster->rows[index].id;
              ActivateWorkspace(*window, std::move(*roster), std::move(id));
            },
            browser.GetWeakPtr(), static_cast<size_t>(key - ui::VKEY_1)));
  }
  return true;
}

}  // namespace magican
