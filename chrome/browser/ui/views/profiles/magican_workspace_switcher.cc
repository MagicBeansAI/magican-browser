// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/profiles/magican_workspace_switcher.h"

#include <algorithm>
#include <array>
#include <compare>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/check.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/unguessable_token.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/importer/external_process_importer_host.h"
#include "chrome/browser/importer/profile_writer.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/magican/startup/workspace_sign_in_path.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"
#include "chrome/browser/profiles/delete_profile_helper.h"
#include "chrome/browser/profiles/keep_alive/profile_keep_alive_types.h"
#include "chrome/browser/profiles/keep_alive/scoped_profile_keep_alive.h"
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
#include "chrome/browser/ui/toasts/toast_controller.h"
#include "chrome/browser/ui/views/frame/installed_app_origin.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "components/signin/public/identity_manager/tribool.h"
#include "components/sync/base/pref_names.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/base_window.h"
#include "ui/events/event_constants.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "url/gurl.h"

namespace magican {
namespace {

using startup::MappedSignInProfile;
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
         row != roster.rows.end() &&
         startup::IsBoundWorkspaceRow(workspace, *row);
}

// The same login owner, principal, engine and route as the window enrolled.
bool IsSameRosterOwner(const WorkspaceRoster& enrolled,
                       const WorkspaceRoster& roster) {
  return enrolled.login_owner.path == roster.login_owner.path &&
         enrolled.login_scope.principal == roster.login_scope.principal &&
         enrolled.engine == roster.engine &&
         enrolled.route_revision == roster.route_revision;
}

// Focus belongs to the latest accepted switch. Window creation, which may
// already be waiting on a profile or session, can still finish in the
// background. Re-selecting the exact same target reuses the pending launch.
struct WorkspaceFocusTarget {
  base::FilePath login_owner;
  std::string principal;
  GURL engine;
  uint64_t route_revision;
  uint64_t custody_revision;
  std::string workspace;
  std::string sign_in_set;
  std::string generation;
  uint32_t color;

  auto operator<=>(const WorkspaceFocusTarget&) const = default;
};

WorkspaceFocusTarget FocusTargetFor(const WorkspaceRoster& roster,
                                    const WorkspaceRow& row) {
  return {roster.login_owner.path,
          roster.login_scope.principal,
          roster.engine,
          roster.route_revision,
          roster.ticket.observed,
          row.id,
          row.sign_in_set,
          row.generation,
          row.color_rgb};
}

struct WorkspaceFocusState {
  base::UnguessableToken latest_switch_request;
  std::optional<WorkspaceFocusTarget> target;
};

WorkspaceFocusState& GetWorkspaceFocusState() {
  static base::NoDestructor<WorkspaceFocusState> state;
  return *state;
}

base::UnguessableToken RecordWorkspaceSwitchRequest(
    base::UnguessableToken request) {
  auto& focus = GetWorkspaceFocusState();
  focus.latest_switch_request = request;
  // An older window must not activate while this selection awaits the roster.
  // That would close the initiating menu on blur and drop its newer request.
  focus.target.reset();
  return request;
}

using WorkspaceLaunchSource =
    base::RepeatingCallback<BrowserWindowInterface*()>;

WorkspaceLaunchSource TrackLaunchSource(BrowserWindowInterface& source) {
  return base::BindRepeating(
      [](base::WeakPtr<BrowserWindowInterface> window) { return window.get(); },
      source.GetWeakPtr());
}

struct WorkspaceRequester {
  base::WeakPtr<BrowserWindowInterface> window;
  WorkspaceRoster roster;
};

auto& PendingTargets() {
  // An ordinary switch can adopt a later requester for the same exact row.
  // A detach launch stays with its original receipt and stale window.
  static base::NoDestructor<
      std::map<WorkspaceFocusTarget, std::optional<WorkspaceRequester>>>
      targets;
  return *targets;
}

BrowserWindowInterface* CurrentSwitchRequester(
    const WorkspaceFocusTarget& target) {
  const auto found = PendingTargets().find(target);
  if (found == PendingTargets().end() || !found->second) {
    return nullptr;
  }
  const auto& requester = *found->second;
  auto* window = requester.window.get();
  return window && CanUseWorkspaceRoster(
                       *window, requester.roster,
                       startup::WorkspaceSessionForWindow(*window).get())
             ? window
             : nullptr;
}

startup::WorkspaceDetachLedger& DetachLedger() {
  static base::NoDestructor<startup::WorkspaceDetachLedger> ledger;
  return *ledger;
}

// The key the window's own session was registered under; empty for an
// untagged window.
base::UnguessableToken WindowSessionKey(const BrowserWindowInterface& window) {
  const auto* init = BrowserInitState::From(&window);
  if (!init || !init->magican_workspace()) {
    return base::UnguessableToken();
  }
  return init->magican_workspace_session_key();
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
  DetachLedger().Forget(key);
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

bool IsMigratedProfile(const base::FilePath& path, std::string_view key) {
  const auto& imports = g_browser_process->local_state()->GetDict(
      prefs::kMagicanLegacyWorkspaceImports);
  const auto* record = imports.FindDict(path.BaseName().AsUTF8Unsafe());
  const auto* mapping_key = record ? record->FindString("mapping_key") : nullptr;
  return mapping_key && *mapping_key == key;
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
  if (path.DirName() != manager->user_data_dir() ||
      (personal && path != roster.login_owner.path)) {
    return false;
  }
  const auto* attributes =
      manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path);
  if (!attributes || attributes->IsSigninRequired()) {
    return false;
  }
  const auto& mappings = g_browser_process->local_state()->GetDict(
      prefs::kMagicanWorkspaceProfiles);
  const auto key =
      base::StrCat({roster.login_scope.principal, "/", workspace.sign_in_set});
  const bool dedicated = attributes->IsMagicanSignInSet() ||
                         IsMigratedProfile(path, key);
  return dedicated != personal && mappings.contains(key) &&
         ProfileDirectoryAvailable(mappings, key,
                                   path.BaseName().AsUTF8Unsafe());
}

bool IsVerifiedPersonalWindow(BrowserWindowInterface& browser,
                              const WorkspaceRoster& roster) {
  if (!CanUseWorkspaceRoster(browser, roster, /*session=*/nullptr)) {
    return false;
  }
  const auto profile_key = reinterpret_cast<uintptr_t>(browser.GetProfile());
  const auto& startup_session = startup::GetStartupSession();
  return startup_session.RequiresNativeCustody(profile_key) &&
         startup_session.VerifiedScope(profile_key) == roster.login_scope;
}

BrowserWindowInterface* FindOpenWorkspace(const WorkspaceRoster& roster,
                                          const WorkspaceRow& target,
                                          bool allow_profile_window = false) {
  // A normal window can already own Personal through the verified profile
  // grant. Other workspaces and pending restores require a window credential.
  const bool allow_personal = allow_profile_window &&
                              target.id == roster.login_scope.workspace &&
                              target.sign_in_set == "personal";
  BrowserWindowInterface* candidate = nullptr;
  GlobalBrowserCollection::GetInstance()->ForEach(
      [&](BrowserWindowInterface* browser) {
        if (browser->IsDeleteScheduled() || !browser->GetWindow()) {
          return true;
        }
        auto session = startup::WorkspaceSessionForWindow(*browser);
        const bool matches_window_session =
            session &&
            session->roster().login_owner.path == roster.login_owner.path &&
            session->roster().route_revision == roster.route_revision &&
            session->roster().login_scope.principal ==
                roster.login_scope.principal &&
            session->workspace().id == target.id &&
            session->workspace().sign_in_set == target.sign_in_set &&
            session->workspace().generation == target.generation &&
            MatchesCurrentWorkspaceProfile(browser->GetProfile(), roster,
                                           target);
        if (matches_window_session ||
            (!session && allow_personal &&
             IsVerifiedPersonalWindow(*browser, roster))) {
          candidate = browser;
          return false;
        }
        return true;
      },
      BrowserCollection::Order::kActivation);
  return candidate;
}

bool FocusOpenWorkspace(const WorkspaceRoster& roster,
                        const WorkspaceRow& target,
                        bool allow_profile_window = false,
                        bool activate = true) {
  auto* candidate = FindOpenWorkspace(roster, target, allow_profile_window);
  if (!candidate) {
    return false;
  }
  if (activate) {
    candidate->GetWindow()->Show();
    candidate->GetWindow()->Activate();
  }
  return true;
}

using RestoreIdentity = BrowserInitState::MagicanWorkspaceRestoreIdentity;

BrowserWindowCreateParams::MagicanWorkspaceBinding BindingForSession(
    const startup::WorkspaceWindowSession& session) {
  const auto& workspace = session.workspace();
  return {session.roster().login_scope.principal, workspace.id,
          workspace.sign_in_set, workspace.color_rgb, workspace.generation};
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
  const auto key =
      base::StrCat({identity.principal, "/", identity.sign_in_set_id});
  const bool dedicated_set = identity.sign_in_set_id != "personal";
  if (!parent_entry || parent_entry->IsMagicanSignInSet() ||
      parent_entry->IsSigninRequired() || !target_entry ||
      target_entry->IsSigninRequired() ||
      (target_entry->IsMagicanSignInSet() ||
       IsMigratedProfile(*target, key)) !=
          dedicated_set) {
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

// Import only profiles with no mapping and no custody of their own. A profile
// signed in to Magician already has Personal under its own credential.
bool IsLegacyImportCandidate(const ProfileAttributesEntry* entry) {
  return entry &&
         entry->GetPath() != ProfileManager::GetGuestProfilePath() &&
         entry->GetPath() != ProfileManager::GetSystemProfilePath() &&
         !entry->IsOmitted() && !entry->IsEphemeral() &&
         !entry->IsSigninRequired() && !entry->IsMagicanSignInSet() &&
         !entry->IsSupervised() &&
         entry->GetIsManaged() != signin::Tribool::kTrue;
}

struct LegacyImport {
  base::FilePath path;
  std::string slug;
  std::string body;
  startup::CustodyTicket ticket;
};

std::optional<WorkspaceRow> ImportLegacyWorkspace(WorkspaceRoster roster,
                                                 LegacyImport request) {
  const auto owner = startup::MakeCustodyOwner(request.path);
  if (!request.ticket.current() ||
      !startup::IsWorkspaceRosterCurrent(roster)) {
    return std::nullopt;
  }
  const auto custody = startup::ReadCustody(owner, roster.engine);
  if (custody.has_value() || custody.error() != startup::CustodyResult::kMissing ||
      !request.ticket.current()) {
    return std::nullopt;
  }
  const auto created =
      startup::CreateWorkspaceFromMenu(roster, std::move(request.body));
  if (created.generation.empty() || !request.ticket.current()) {
    return std::nullopt;
  }
  auto updated = startup::ReadWorkspaceRoster(roster.login_owner, roster.ticket);
  if (!updated || updated->login_scope != roster.login_scope ||
      updated->route_revision != roster.route_revision) {
    return std::nullopt;
  }
  const auto row =
      std::ranges::find(updated->rows, request.slug, &WorkspaceRow::id);
  if (row == updated->rows.end() || row->generation != created.generation ||
      row->sign_in_set == "personal") {
    return std::nullopt;
  }
  return *row;
}

void StoreImportedProfile(WorkspaceRoster roster,
                          base::FilePath path,
                          startup::CustodyTicket ticket,
                          std::optional<WorkspaceRow> row) {
  if (!row || !ticket.current() ||
      !startup::IsWorkspaceRosterEpochCurrent(roster) ||
      !g_browser_process || !g_browser_process->profile_manager() ||
      !g_browser_process->local_state()) {
    return;
  }
  auto* manager = g_browser_process->profile_manager();
  if (!IsLegacyImportCandidate(
          manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(
              path))) {
    return;
  }
  const auto directory = path.BaseName().AsUTF8Unsafe();
  auto* local = g_browser_process->local_state();
  const auto key =
      base::StrCat({roster.login_scope.principal, "/", row->sign_in_set});
  if (!ProfileDirectoryAvailable(
          local->GetDict(prefs::kMagicanWorkspaceProfiles), key, directory)) {
    return;
  }
  {
    ScopedDictPrefUpdate imports(local, prefs::kMagicanLegacyWorkspaceImports);
    auto* record = imports->FindDict(directory);
    const auto* slug = record ? record->FindString("slug") : nullptr;
    if (!slug || *slug != row->id) {
      return;
    }
    record->Set("mapping_key", key);
      record->Set("sign_in_set", row->sign_in_set);
    record->Set("generation", row->generation);
    ScopedDictPrefUpdate mappings(local, prefs::kMagicanWorkspaceProfiles);
    mappings->Set(key, directory);
  }
  startup::NotifyWorkspaceMetadataChanged(roster.login_owner.path, row->id);
}

void ImportUnmappedProfiles(std::optional<WorkspaceRoster> roster) {
  if (!roster || roster->login_scope.workspace != "default" ||
      !g_browser_process || !g_browser_process->profile_manager() ||
      !g_browser_process->local_state()) {
    return;
  }
  RememberRestoreLoginProfile(*roster);
  auto* manager = g_browser_process->profile_manager();
  auto* local = g_browser_process->local_state();
  const auto& mappings = local->GetDict(prefs::kMagicanWorkspaceProfiles);
  const auto personal = MappedSignInProfile(
      mappings, base::StrCat({roster->login_scope.principal, "/personal"}),
      manager->user_data_dir());
  if (personal != roster->login_owner.path) {
    return;
  }
  std::vector<LegacyImport> requests;
  {
    ScopedDictPrefUpdate imports(local, prefs::kMagicanLegacyWorkspaceImports);
    for (const auto* entry :
         manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
      if (!IsLegacyImportCandidate(entry) ||
          entry->GetPath().DirName() != manager->user_data_dir()) {
        continue;
      }
      const auto& path = entry->GetPath();
      const auto directory = path.BaseName().AsUTF8Unsafe();
      if (std::ranges::any_of(mappings, [&](const auto& mapping) {
            return mapping.second.is_string() &&
                   mapping.second.GetString() == directory;
          })) {
        continue;
      }
      auto* record = imports->FindDict(directory);
      if (!record) {
        const auto id = base::Uuid::GenerateRandomV4().AsLowercaseString();
        record = imports->Set(
            directory,
            base::DictValue()
                .Set("slug", base::StrCat({"legacy-", id.substr(0, 23)}))
                .Set("request_id", id)
                .Set("label", base::UTF16ToUTF8(entry->GetLocalProfileName()))
                .Set("principal", roster->login_scope.principal))
                     ->GetIfDict();
      }
      const auto* slug = record->FindString("slug");
      const auto* request_id = record->FindString("request_id");
      const auto* label = record->FindString("label");
      const auto* principal = record->FindString("principal");
      if (!slug || !request_id || !label || !principal ||
          *principal != roster->login_scope.principal ||
          record->contains("mapping_key")) {
        continue;
      }
      auto body = base::WriteJson(base::DictValue()
                                      .Set("slug", *slug)
                                      .Set("display_name", *label)
                                      .Set("request_id", *request_id)
                                      .Set("sign_ins", "own"));
      if (body) {
        requests.push_back(
            {path, *slug, std::move(*body),
             startup::ObserveCustody(startup::MakeCustodyOwner(path))});
      }
    }
  }
  if (requests.empty()) {
    return;
  }
  // Ensure a crash between create and reply can replay the exact same receipt.
  local->CommitPendingWrite(base::BindOnce(
      [](WorkspaceRoster roster, std::vector<LegacyImport> requests) {
        auto worker = base::ThreadPool::CreateSequencedTaskRunner(
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE});
        for (auto& request : requests) {
          auto reply = base::BindOnce(&StoreImportedProfile, roster,
                                      request.path, request.ticket);
          worker->PostTaskAndReplyWithResult(
              FROM_HERE,
              base::BindOnce(&ImportLegacyWorkspace, roster, std::move(request)),
              std::move(reply));
        }
      },
      std::move(*roster), std::move(requests)));
}

void TryImportLegacyProfiles(base::WeakPtr<BrowserWindowInterface> window,
                             size_t retry) {
  if (!window || window->IsDeleteScheduled() ||
      startup::RequiresWorkspaceWindowSession(*window)) {
    return;
  }
  ReadWorkspaceMenu(
      *window, base::BindOnce(
                   [](base::WeakPtr<BrowserWindowInterface> window, size_t retry,
                      std::optional<WorkspaceRoster> roster) {
                     if (roster) {
                       ImportUnmappedProfiles(std::move(roster));
                       return;
                     }
                     constexpr std::array kRetryDelays = {
                         base::Seconds(1), base::Seconds(2), base::Seconds(4),
                         base::Seconds(8)};
                     if (window && retry < kRetryDelays.size()) {
                       base::SequencedTaskRunner::GetCurrentDefault()
                           ->PostDelayedTask(
                               FROM_HERE,
                               base::BindOnce(&TryImportLegacyProfiles, window,
                                              retry + 1),
                               kRetryDelays[retry]);
                     }
                   },
                   window, retry));
}

void CreateWorkspaceWindow(
    BrowserWindowInterface* source,
    Profile& profile,
    std::string workspace_hint,
    scoped_refptr<startup::WorkspaceWindowSession> session,
    base::ScopedClosureRunner finish,
    bool new_sign_in_set = false,
    base::OnceCallback<bool(BrowserWindowInterface*)> prepare = {},
    base::RepeatingCallback<bool()> should_activate = {},
    WorkspaceLaunchSource launch_source = {}) {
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
  } else if (const auto* init =
                 source ? BrowserInitState::From(source) : nullptr;
             init && source->GetProfile() == &profile &&
             init->magican_workspace_restore_hint() ==
                 params.magican_workspace_restore_hint) {
    params.magican_workspace_restore_reference =
        init->magican_workspace_restore_reference();
  }
  if (source && !launch_source) {
    launch_source = TrackLaunchSource(*source);
  }
  CreateBrowserWindow(
      std::move(params),
      base::BindOnce(
          [](WorkspaceLaunchSource launch_source, bool detached,
             base::UnguessableToken key, base::ScopedClosureRunner finish,
             bool new_sign_in_set,
             base::OnceCallback<bool(BrowserWindowInterface*)> prepare,
             base::RepeatingCallback<bool()> should_activate,
             BrowserWindowInterface* browser) {
            auto* source = launch_source ? launch_source.Run() : nullptr;
            const bool has_session = !key.is_empty();
            auto issued = has_session && browser
                              ? startup::WorkspaceSessionForWindow(*browser)
                              : nullptr;
            if (!browser ||
                (detached ? !has_session || !prepare
                          : !source || source->IsDeleteScheduled()) ||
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
              if (prepare) {
                std::move(prepare).Run(nullptr);
              }
              return;
            }
            if (has_session) {
              WindowCloseSubscriptions().emplace(
                  key, browser->RegisterBrowserDidClose(
                           base::BindRepeating(&DetachWindow, key)));
            }
            if (prepare) {
              auto created = browser->GetWeakPtr();
              const bool opened = std::move(prepare).Run(browser);
              if (!created) {
                return;
              }
              // The handoff may reuse a pinned tab in a window that appeared
              // during creation. Keep that window focused and drop this one.
              if (!opened || created->GetTabStripModel()->empty()) {
                created->GetWindow()->Close();
                return;
              }
            }
            if (browser->GetTabStripModel()->empty()) {
              chrome::AddTabAt(browser, GURL("about:blank"), -1,
                               /*foreground=*/true);
            }
            if (should_activate && !should_activate.Run()) {
              browser->GetWindow()->ShowInactive();
              return;
            }
            browser->GetWindow()->Show();
            browser->GetWindow()->Activate();
            if (new_sign_in_set && issued && issued->current()) {
              if (auto* toasts = ToastController::From(browser)) {
                toasts->MaybeShowToast(
                    ToastParams(ToastId::kMagicanFreshWorkspaceSignIns));
              }
            }
          },
          std::move(launch_source), !source, key, std::move(finish),
          new_sign_in_set, std::move(prepare), std::move(should_activate)));
}

// The sync profile the engine bound to this fresh sign-in set, if exactly one.
// Blocking: called on a worker thread. The roster's rows do not carry the
// sync-profile identity (the engine roster payload grows it in a sibling
// slice), so the fresh-create path asks the same owner status the scoped
// Settings sync page reads (settings_ui_service.cc ReadLocalSyncProfile) and
// matches the profile whose sign_in_binding names this workspace's set.
// The comparison is the same two-sided proof the Settings tab applies
// (settings_ui::HasWorkspaceSyncTabsBinding, sync_settings_state.h):
// the engine's current binding_target and the row's sign_in_binding must both
// name this workspace's sign-in set (never a workspace generation, so every
// window sharing the set agrees). When the authenticated roster already pins
// a sync_profile_id, only that exact profile may resolve. StageFreshSetSync
// applies through this Mac's local loopback route, so the chosen row must also list
// "local" in its members — the membership ReadLocalSyncProfile verifies.
// Zero or more than one match fails closed: an ambiguous or absent binding
// is not a sync identity.
std::string ResolveFreshSetSyncProfile(
    const startup::WorkspaceWindowSession& session) {
  const auto reply = session.Request(
      "GET", "/api/magician/v2/settings/browser-sync", {});
  if (!reply || reply->status != 200) {
    return {};
  }
  const auto result =
      base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  const auto* profiles = result ? result->FindList("profiles") : nullptr;
  if (!profiles) {
    return std::string();
  }
  const auto& workspace = session.workspace();
  const auto binding_matches = [&workspace](const base::DictValue* binding) {
    if (!binding) {
      return false;
    }
    const auto* set = binding->FindString("sign_in_set");
    return set && !workspace.sign_in_set.empty() &&
           *set == workspace.sign_in_set;
  };
  if (!binding_matches(result->FindDict("binding_target"))) {
    return std::string();
  }
  std::string resolved;
  for (const auto& value : *profiles) {
    const auto* profile = value.GetIfDict();
    const auto* id = profile ? profile->FindString("id") : nullptr;
    if (!id || !binding_matches(profile->FindDict("sign_in_binding")) ||
        (workspace.sync_profile_id && *id != *workspace.sync_profile_id)) {
      continue;
    }
    const auto* members = profile->FindList("members");
    const bool local_member =
        members && std::ranges::any_of(*members, [](const base::Value& entry) {
          const auto* member = entry.GetIfDict();
          const auto* name = member ? member->FindString("member") : nullptr;
          return name && *name == "local";
        });
    if (!local_member || !resolved.empty() ||
        !sync::IsValidSyncProfileId(*id)) {
      return std::string();
    }
    resolved = *id;
  }
  return resolved;
}

// Record on a fresh sign-in set that it was created from the engine's synced
// data for `sync_profile_id`, so the profile applies that data once transport
// allows, signed out. This is an explicit stage, not a StageBookmarkJoin:
// the join's fencing (a verified sign-in-set guard tied to a Welcome
// document, a live device-pipe lease, an installed verified key) cannot be
// satisfied here by design — the set is signed out and brand new. The same
// prefs the sync page (slice F4) and the paired-join flow write are staged;
// v1 reads them once when the SyncService is built, so the apply itself owes
// a relaunch, and a Mac whose Keychain has no key for this sync profile yet
// applies nothing until one is made or joined in the scoped Settings sync
// page. kFreshSetApplyPendingPref records that owed apply for that surface.
void StageFreshSetSync(Profile& profile, const std::string& sync_profile_id) {
  auto* prefs = profile.GetPrefs();
  if (sync_profile_id.empty() || !sync::IsValidSyncProfileId(sync_profile_id) ||
      sync::ReadSyncSettings(*prefs)) {
    return;
  }
  prefs->SetString(sync::kSyncProfileIdPref, sync_profile_id);
  // The local route: this Mac's engine over loopback. A signed-out fresh set
  // cannot hold the verified device-pipe lease the pipe route needs, and the
  // transport fails closed rather than trying the other route.
  prefs->SetString(sync::kSyncRoutePref, sync::kRouteLocal);
  prefs->SetBoolean(syncer::prefs::kEnableLocalSyncBackend, true);
  prefs->SetBoolean(sync::kFreshSetApplyPendingPref, true);
}

void FinishWorkspaceLaunch(
    WorkspaceLaunchSource launch_source,
    base::FilePath target_path,
    base::ScopedClosureRunner finish,
    bool new_sign_in_set,
    base::RepeatingCallback<bool()> should_activate,
    scoped_refptr<startup::WorkspaceWindowSession> session,
    std::string fresh_sync_profile_id) {
  auto* source = launch_source.Run();
  if (!source || source->IsDeleteScheduled() || !session ||
      !session->current() || !g_browser_process ||
      !g_browser_process->profile_manager()) {
    return;
  }
  auto* profile =
      g_browser_process->profile_manager()->GetProfileByPath(target_path);
  if (!MatchesCurrentWorkspaceProfile(profile, session->roster(),
                                      session->workspace()) ||
      FocusOpenWorkspace(
          session->roster(), session->workspace(),
          /*allow_profile_window=*/false,
          /*activate=*/!should_activate || should_activate.Run())) {
    return;
  }
  if (new_sign_in_set) {
    StageFreshSetSync(*profile, fresh_sync_profile_id);
    source = launch_source.Run();
    if (!source || source->IsDeleteScheduled()) {
      return;
    }
  }
  CreateWorkspaceWindow(source, *profile, std::string(), std::move(session),
                        std::move(finish), new_sign_in_set, /*prepare=*/{},
                        std::move(should_activate), std::move(launch_source));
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
  CreateWorkspaceWindow(source.get(), *source->GetProfile(),
                        std::move(workspace_hint), std::move(issued_session),
                        base::ScopedClosureRunner());
}

void OnProfileReady(WorkspaceLaunchSource launch_source,
                    WorkspaceRoster roster,
                    std::string workspace_id,
                    base::FilePath expected_path,
                    base::ScopedClosureRunner finish,
                    bool new_sign_in_set,
                    base::RepeatingCallback<bool()> should_activate,
                    Profile* profile) {
  auto* source = launch_source.Run();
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
          [](WorkspaceRoster roster, std::string workspace_id,
             bool resolve_sync_profile)
              -> std::pair<scoped_refptr<startup::WorkspaceWindowSession>,
                           std::string> {
            auto session = startup::MintWorkspaceWindowSession(
                std::move(roster), workspace_id);
            std::string sync_profile_id;
            if (session && resolve_sync_profile) {
              sync_profile_id = ResolveFreshSetSyncProfile(*session);
            }
            return {std::move(session), std::move(sync_profile_id)};
          },
          std::move(roster), std::move(workspace_id), new_sign_in_set),
      base::BindOnce(&FinishWorkspaceLaunch, std::move(launch_source),
                     std::move(expected_path), std::move(finish),
                     new_sign_in_set, std::move(should_activate)));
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

void ResolveSignInProfile(
    WorkspaceLaunchSource launch_source,
    WorkspaceRoster roster,
    WorkspaceRow target,
    base::ScopedClosureRunner finish,
    base::RepeatingCallback<bool()> should_activate = {}) {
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
        [](WorkspaceLaunchSource launch_source, WorkspaceRoster roster,
           std::string workspace_id, base::ScopedClosureRunner finish,
           base::RepeatingCallback<bool()> should_activate, Profile* profile) {
          if (profile) {
            OnProfileReady(
                std::move(launch_source), std::move(roster),
                std::move(workspace_id), profile->GetPath(), std::move(finish),
                /*new_sign_in_set=*/true, std::move(should_activate), profile);
          }
        },
        std::move(launch_source), std::move(roster), target.id,
        std::move(finish), std::move(should_activate)));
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
    if (!entry || entry->IsSigninRequired() ||
        (!entry->IsMagicanSignInSet() && !IsMigratedProfile(path, key))) {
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
  auto callback = base::BindOnce(
      &OnProfileReady, std::move(launch_source), std::move(roster), target.id,
      path, std::move(finish), creating, std::move(should_activate));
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
  return init && init->magican_paired_product_key().is_empty() &&
         !init->magican_workspace() &&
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

bool WorkspaceOwnsAvatarPromo(BrowserWindowInterface& browser) {
  return WorkspaceSwitcherEnabled(browser) &&
         (startup::RequiresWorkspaceWindowSession(browser) ||
          startup::GetStartupSession()
              .VerifiedScope(reinterpret_cast<uintptr_t>(browser.GetProfile()))
              .has_value());
}

void OpenDetachedWorkspaceWindow(
    Profile& profile,
    scoped_refptr<startup::WorkspaceWindowSession> session,
    base::OnceCallback<bool(BrowserWindowInterface*)> prepare) {
  if (!session || !session->current() || !IsEligibleProfile(&profile) ||
      !base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces) ||
      !g_browser_process || !g_browser_process->local_state() ||
      !g_browser_process->profile_manager()) {
    std::move(prepare).Run(nullptr);
    return;
  }
  const auto& roster = session->roster();
  const auto& row = session->workspace();
  auto* manager = g_browser_process->profile_manager();
  auto* local = g_browser_process->local_state();
  const auto key =
      base::StrCat({roster.login_scope.principal, "/", row.sign_in_set});
  const auto& path = profile.GetPath();
  const auto directory = path.BaseName().AsUTF8Unsafe();
  const auto& mappings = local->GetDict(prefs::kMagicanWorkspaceProfiles);
  const auto* attributes =
      manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path);
  if (row.sign_in_set == "personal" && roster.login_owner.path == path &&
      path.DirName() == manager->user_data_dir() && !mappings.contains(key) &&
      attributes && !attributes->IsSigninRequired() &&
      !attributes->IsMagicanSignInSet() &&
      ProfileDirectoryAvailable(mappings, key, directory)) {
    ScopedDictPrefUpdate update(local, prefs::kMagicanWorkspaceProfiles);
    update->Set(key, directory);
  }
  if (!MatchesCurrentWorkspaceProfile(&profile, roster, row)) {
    std::move(prepare).Run(nullptr);
    return;
  }
  CreateWorkspaceWindow(nullptr, profile, std::string(), std::move(session),
                        base::ScopedClosureRunner(), /*new_sign_in_set=*/false,
                        std::move(prepare));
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
    CreateWorkspaceWindow(&source, *source.GetProfile(), std::move(hint),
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

std::optional<RestoreIdentity> ImportedWorkspaceIdentity(
    const base::FilePath& profile_path) {
  if (!g_browser_process || !g_browser_process->local_state()) {
    return std::nullopt;
  }
  const auto& imports = g_browser_process->local_state()->GetDict(
      prefs::kMagicanLegacyWorkspaceImports);
  const auto* record =
      imports.FindDict(profile_path.BaseName().AsUTF8Unsafe());
  if (!record || !record->contains("mapping_key")) {
    return std::nullopt;
  }
  const auto* principal = record->FindString("principal");
  const auto* slug = record->FindString("slug");
  const auto* sign_in_set = record->FindString("sign_in_set");
  const auto* generation = record->FindString("generation");
  if (!principal || !slug || !sign_in_set || !generation) {
    return std::nullopt;
  }
  return RestoreIdentity{*principal, *slug, *sign_in_set, *generation};
}

void RestoreWorkspaceWindow(BrowserWindowInterface& browser,
                            base::OnceClosure on_restored) {
  auto* init = BrowserInitState::From(&browser);
  if (!init || !init->magican_paired_product_key().is_empty() ||
      init->magican_workspace() || !WorkspaceSwitcherEnabled(browser) ||
      browser.IsDeleteScheduled()) {
    return;
  }
  auto identity = init->magican_workspace_restore_identity();
  if (!identity && !init->RequiresMagicanWorkspaceSession()) {
    auto imported = ImportedWorkspaceIdentity(browser.GetProfile()->GetPath());
    if (imported && init->RestoreImportedMagicanWorkspace(*imported)) {
      identity = std::move(imported);
    } else if (!imported) {
      TryImportLegacyProfiles(browser.GetWeakPtr(), 0);
    }
  }
  if (!identity) {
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

namespace {

using startup::WorkspaceSignInMigration;

std::string SignInMigrationKey(std::string_view principal,
                               const WorkspaceSignInMigration& migration) {
  return base::WriteJson(base::ListValue()
                             .Append(principal)
                             .Append(migration.workspace)
                             .Append(migration.workspace_generation)
                             .Append(migration.previous_set)
                             .Append(migration.share_with)
                             .Append(migration.destination_generation)
                             .Append(migration.current_set)
                             .Append(migration.purge_after))
      .value();
}

ProfileManager* SignInProfileManager() {
  return g_browser_process && g_browser_process->local_state()
             ? g_browser_process->profile_manager()
             : nullptr;
}

std::optional<WorkspaceRoster> RefreshSignInMigrationRoster(
    WorkspaceRoster roster) {
  if (!startup::IsWorkspaceRosterCurrent(roster)) {
    return std::nullopt;
  }
  auto current =
      startup::ReadWorkspaceRoster(roster.login_owner, roster.ticket);
  if (!current || current->login_scope != roster.login_scope ||
      current->engine != roster.engine ||
      current->route_revision != roster.route_revision ||
      !startup::IsWorkspaceRosterCurrent(roster)) {
    return std::nullopt;
  }
  return current;
}

std::optional<base::FilePath> ProfileForMigrationSet(
    const WorkspaceRoster& roster,
    std::string_view set) {
  auto* manager = SignInProfileManager();
  if (!manager) {
    return std::nullopt;
  }

  const auto key = base::StrCat({roster.login_scope.principal, "/", set});
  const auto& mappings = g_browser_process->local_state()->GetDict(
      prefs::kMagicanWorkspaceProfiles);
  const auto& root = manager->user_data_dir();
  const bool personal = set == "personal";
  auto path = personal ? std::make_optional(roster.login_owner.path)
                       : MappedSignInProfile(mappings, key, root);
  if (!path || path->empty() || path->DirName() != root ||
      !ProfileDirectoryAvailable(mappings, key,
                                 path->BaseName().AsUTF8Unsafe())) {
    return std::nullopt;
  }
  const auto* entry =
      manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(
          *path);
  if (!entry || entry->IsSigninRequired() ||
      (entry->IsMagicanSignInSet() || IsMigratedProfile(*path, key)) ==
          personal) {
    return std::nullopt;
  }
  return path;
}

bool CommittedSignInMove(const WorkspaceRoster& roster,
                         const WorkspaceSignInMigration& migration,
                         const base::FilePath& source_path,
                         const base::FilePath& target_path) {
  const auto* completion =
      g_browser_process->local_state()
          ->GetDict(prefs::kMagicanSignInMigrationCompletions)
          .FindDict(
              SignInMigrationKey(roster.login_scope.principal, migration));
  const auto* source =
      completion ? completion->FindString("source_path") : nullptr;
  const auto* target =
      completion ? completion->FindString("target_path") : nullptr;
  return completion && completion->FindBool("committed") == true && source &&
         target && *source == source_path.AsUTF8Unsafe() &&
         *target == target_path.AsUTF8Unsafe();
}

bool CanRetireSignInProfile(const WorkspaceSignInMigration& migration,
                            const base::FilePath& profile_path) {
  auto* manager = SignInProfileManager();
  base::Time expiry;
  return manager && !manager->HasUsedProfilePath(profile_path) &&
         base::Time::FromUTCString(migration.purge_after.c_str(), &expiry) &&
         expiry <= base::Time::Now();
}

struct SignInMoveWindow {
  base::WeakPtr<BrowserWindowInterface> window;
  scoped_refptr<startup::WorkspaceWindowSession> session;
  base::FilePath profile_path;

  bool current() const {
    return window && !window->IsDeleteScheduled() &&
           window->GetProfile()->GetPath() == profile_path &&
           startup::WorkspaceSessionForWindow(*window) == session;
  }
};

constexpr uint16_t kSignInMoveItems =
    user_data_importer::HISTORY | user_data_importer::FAVORITES;

class SignInImportObserver : public importer::ImporterProgressObserver {
 public:
  using Imports = std::map<std::string, std::unique_ptr<SignInImportObserver>>;

  SignInImportObserver(std::string key,
                       WorkspaceRoster roster,
                       WorkspaceSignInMigration migration,
                       SignInMoveWindow reopen,
                       bool retire_source,
                       base::FilePath source_path,
                       base::OnceCallback<void(bool)> on_migrated)
      : key_(std::move(key)),
        roster_(std::move(roster)),
        migration_(std::move(migration)),
        reopen_(std::move(reopen)),
        retire_source_(retire_source),
        source_path_(std::move(source_path)),
        on_migrated_(std::move(on_migrated)) {}

  static Imports& PendingImports() {
    static base::NoDestructor<Imports> imports;
    return *imports;
  }

  void LoadTarget() {
    auto* manager = SignInProfileManager();
    auto callback = base::BindOnce(&SignInImportObserver::OnTargetProfileReady,
                                   base::Unretained(this));
    if (auto path = ProfileForMigrationSet(roster_, migration_.current_set)) {
      manager->LoadProfileByPath(*path, /*incognito=*/false,
                                 std::move(callback));
      return;
    }

    const auto key = base::StrCat(
        {roster_.login_scope.principal, "/", migration_.current_set});
    if (auto pending = PendingSignInProfiles().find(key);
        pending != PendingSignInProfiles().end()) {
      pending->second.push_back(std::move(callback));
      return;
    }
    // An existing invalid mapping is an authority failure, not a reason to
    // replace the profile. A missing dedicated profile may be provisioned.
    const auto& mappings = g_browser_process->local_state()->GetDict(
        prefs::kMagicanWorkspaceProfiles);
    if (migration_.current_set == "personal" || mappings.contains(key) ||
        !profiles::IsProfileCreationAllowed()) {
      Finish(false);
      return;
    }
    const auto path = manager->GenerateNextProfileDirectoryPath();
    PendingSignInProfiles()[key].push_back(std::move(callback));
    manager->CreateProfileAsync(
        path, base::BindOnce(&StoreNewSignInProfile, key, path));
  }

  void ImportStarted() override {}
  void ImportItemStarted(user_data_importer::ImportItem item) override {}
  void ImportItemEnded(user_data_importer::ImportItem item) override {
    ended_items_ |= item;
  }
  void ImportItemFailed(user_data_importer::ImportItem item,
                        importer::ImportItemError error) override {
    failed_ = true;
  }

  void ImportEnded() override {
    if (failed_ || ended_items_ != kSignInMoveItems) {
      Finish(false);
      return;
    }
    // ImportItemEnded only confirms that the bookmark model received data.
    // A retirement receipt also requires the file write to succeed.
    bookmark_commit_deadline_.Start(
        FROM_HERE, base::Seconds(15),
        base::BindOnce(&SignInImportObserver::Finish,
                       weak_factory_.GetWeakPtr(), false));
    writer_->CommitImportedBookmarks(base::BindOnce(
        &SignInImportObserver::OnBookmarkCommit, weak_factory_.GetWeakPtr()));
  }

 private:
  void OnBookmarkCommit(bool committed) {
    bookmark_commit_deadline_.Stop();
    if (!committed ||
        !base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            base::BindOnce(&RefreshSignInMigrationRoster, roster_),
            base::BindOnce(&SignInImportObserver::RecordCompletedImport,
                           base::Unretained(this)))) {
      Finish(false);
    }
  }

  bool ProfilesStillMatch(const WorkspaceRoster& roster) const {
    return SignInProfileManager() &&
           startup::IsWorkspaceRosterEpochCurrent(roster) &&
           startup::WorkspaceSignInMigrationMatchesRows(roster, migration_) &&
           ProfileForMigrationSet(roster, migration_.previous_set) ==
               source_path_ &&
           ProfileForMigrationSet(roster, migration_.current_set) ==
               target_path_ &&
           source_path_ != target_path_;
  }

  void OnTargetProfileReady(Profile* target) {
    if (!IsEligibleProfile(target)) {
      Finish(false);
      return;
    }
    target_keep_alive_ = ScopedProfileKeepAlive::TryAcquire(
        target, ProfileKeepAliveOrigin::kMagicanImport);
    if (!target_keep_alive_) {
      Finish(false);
      return;
    }
    target_path_ = target->GetPath();
    // Profile creation/loading is asynchronous. Check live rows and both
    // profile paths again before handing anything to the importer.
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            base::BindOnce(&RefreshSignInMigrationRoster, roster_),
            base::BindOnce(&SignInImportObserver::StartImport,
                           base::Unretained(this)))) {
      Finish(false);
    }
  }

  void StartImport(std::optional<WorkspaceRoster> current) {
    if (!current || !ProfilesStillMatch(*current)) {
      Finish(false);
      return;
    }
    roster_ = std::move(*current);
    if (retire_source_) {
      if (!CanRetireSignInProfile(migration_, source_path_)) {
        Finish(false);
        return;
      }
    } else if (CommittedSignInMove(roster_, migration_, source_path_,
                                   target_path_)) {
      Finish(true);
      return;
    }
    auto* target = SignInProfileManager()->GetProfileByPath(target_path_);
    if (!IsEligibleProfile(target)) {
      Finish(false);
      return;
    }
    user_data_importer::SourceProfile source;
    source.importer_type = user_data_importer::TYPE_CHROMIUM;
    source.source_path = source_path_;
    source.services_supported = kSignInMoveItems;
    source.browser_id = "magican";
    source.profile_dir = source_path_.BaseName().AsUTF8Unsafe();
    // The importer owns its lifetime from StartImportSettings onward.
    auto* importer = new ExternalProcessImporterHost();
    writer_ = base::MakeRefCounted<ProfileWriter>(target);
    importer->set_headless();
    importer->set_require_complete_chromium_copy();
    importer->set_observer(this);
    importer->StartImportSettings(source, target, kSignInMoveItems,
                                  writer_.get());
  }

  void RecordCompletedImport(std::optional<WorkspaceRoster> current) {
    if (!current || !ProfilesStillMatch(*current)) {
      Finish(false);
      return;
    }
    roster_ = std::move(*current);
    if (retire_source_) {
      // A successful final copy belongs to this retirement attempt only.
      Finish(true);
      return;
    }
    auto* local = g_browser_process->local_state();
    {
      ScopedDictPrefUpdate receipts(local,
                                    prefs::kMagicanSignInMigrationCompletions);
      receipts->Set(key_, base::DictValue()
                              .Set("source_path", source_path_.AsUTF8Unsafe())
                              .Set("target_path", target_path_.AsUTF8Unsafe()));
    }
    local->CommitPendingWrite(base::BindOnce(
        &SignInImportObserver::MarkCommitted, base::Unretained(this)));
  }

  void MarkCommitted() {
    if (!ProfilesStillMatch(roster_)) {
      Finish(false);
      return;
    }
    auto* local = g_browser_process->local_state();
    bool found = false;
    {
      ScopedDictPrefUpdate receipts(local,
                                    prefs::kMagicanSignInMigrationCompletions);
      if (auto* receipt = receipts->FindDict(key_)) {
        receipt->Set("committed", true);
        found = true;
      }
    }
    if (!found) {
      Finish(false);
      return;
    }
    local->CommitPendingWrite(base::BindOnce(&SignInImportObserver::Finish,
                                             base::Unretained(this), true));
  }

  void Finish(bool migrated) {
    // Keep this observer alive through the reply, but release its key before
    // a caller can initiate a new operation from that reply.
    auto owner = PendingImports().extract(key_);
    CHECK(!owner.empty());
    if (migrated && !ProfilesStillMatch(roster_)) {
      migrated = false;
    }
    if (migrated && retire_source_) {
      migrated = CanRetireSignInProfile(migration_, source_path_);
      if (migrated) {
        // Profile creation and the deletion claim share this UI sequence.
        SignInProfileManager()
            ->GetDeleteProfileHelper()
            .MaybeScheduleProfileForDeletion(
                source_path_, base::DoNothing(),
                ProfileMetrics::DELETE_PROFILE_SETTINGS);
      }
    } else if (migrated && reopen_.current()) {
      ReopenConfirmedWorkspace();
    }
    std::move(on_migrated_).Run(migrated);
  }

  void ReopenConfirmedWorkspace() {
    auto& window = *reopen_.window;
    if (CanUseWorkspaceRoster(window, roster_, reopen_.session.get())) {
      ActivateWorkspace(window, std::move(roster_), migration_.workspace);
      return;
    }
    // A window on the previous profile is now stale for normal switching.
    // Only its exact confirmed migration may reopen the same workspace.
    if (!reopen_.session || reopen_.profile_path != source_path_ ||
        !IsSameRosterOwner(reopen_.session->roster(), roster_) ||
        reopen_.session->workspace().id != migration_.workspace ||
        reopen_.session->workspace().generation !=
            migration_.workspace_generation ||
        reopen_.session->workspace().sign_in_set != migration_.previous_set ||
        !WorkspaceSwitcherEnabled(window)) {
      return;
    }
    auto* profile = SignInProfileManager()->GetProfileByPath(target_path_);
    // The usual launch path mints and verifies the target session.
    OnProfileReady(TrackLaunchSource(window), std::move(roster_),
                   migration_.workspace, target_path_,
                   base::ScopedClosureRunner(), /*new_sign_in_set=*/false,
                   /*should_activate=*/{}, profile);
  }

  const std::string key_;
  WorkspaceRoster roster_;
  const WorkspaceSignInMigration migration_;
  const SignInMoveWindow reopen_;
  const bool retire_source_;
  const base::FilePath source_path_;
  base::FilePath target_path_;
  base::OnceCallback<void(bool)> on_migrated_;
  std::unique_ptr<ScopedProfileKeepAlive> target_keep_alive_;
  scoped_refptr<ProfileWriter> writer_;
  uint16_t ended_items_ = 0;
  bool failed_ = false;
  base::OneShotTimer bookmark_commit_deadline_;
  base::WeakPtrFactory<SignInImportObserver> weak_factory_{this};
};

void BeginSignInMove(WorkspaceRoster roster,
                     WorkspaceSignInMigration migration,
                     SignInMoveWindow reopen,
                     bool retire_source,
                     base::OnceCallback<void(bool)> on_migrated) {
  if (!startup::IsWorkspaceRosterEpochCurrent(roster) ||
      !startup::WorkspaceSignInMigrationMatchesRows(roster, migration)) {
    std::move(on_migrated).Run(false);
    return;
  }
  const auto source = ProfileForMigrationSet(roster, migration.previous_set);
  const auto target = ProfileForMigrationSet(roster, migration.current_set);
  if (!source || *source == roster.login_owner.path || source == target) {
    std::move(on_migrated).Run(false);
    return;
  }
  auto key = SignInMigrationKey(roster.login_scope.principal, migration);
  auto& pending = SignInImportObserver::PendingImports();
  if (pending.contains(key)) {
    std::move(on_migrated).Run(false);
    return;
  }
  auto observer = std::make_unique<SignInImportObserver>(
      key, std::move(roster), std::move(migration), std::move(reopen),
      retire_source, *source, std::move(on_migrated));
  auto* request = observer.get();
  pending.emplace(std::move(key), std::move(observer));
  request->LoadTarget();
}

void ReconcileSignInMigrations(WorkspaceRoster roster) {
  using Snapshot =
      std::pair<WorkspaceRoster, std::vector<WorkspaceSignInMigration>>;
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      base::BindOnce(
          [](WorkspaceRoster previous) -> std::optional<Snapshot> {
            auto current = RefreshSignInMigrationRoster(std::move(previous));
            if (!current) {
              return std::nullopt;
            }
            auto migrations = startup::ReadWorkspaceSignInMigrations(*current);
            return Snapshot(std::move(*current), std::move(migrations));
          },
          std::move(roster)),
      base::BindOnce([](std::optional<Snapshot> snapshot) {
        auto* manager = SignInProfileManager();
        if (!manager || !snapshot ||
            !startup::IsWorkspaceRosterEpochCurrent(snapshot->first)) {
          return;
        }
        const auto& [roster, migrations] = *snapshot;
        // Closing the last window does not flush every file writer. Retire
        // only after a fresh complete copy of a source unused this process.
        for (const auto& migration : migrations) {
          if (!startup::WorkspaceSignInMigrationMatchesRows(roster,
                                                            migration)) {
            continue;
          }
          const auto source =
              ProfileForMigrationSet(roster, migration.previous_set);
          const auto target =
              ProfileForMigrationSet(roster, migration.current_set);
          if (!source || *source == roster.login_owner.path ||
              source == target) {
            continue;
          }
          const auto key =
              SignInMigrationKey(roster.login_scope.principal, migration);
          if (SignInImportObserver::PendingImports().contains(key)) {
            continue;
          }
          const bool retire_source = CanRetireSignInProfile(migration, *source);
          if (retire_source || !target ||
              !CommittedSignInMove(roster, migration, *source, *target)) {
            // A menu refresh starts one move and owns no window to reopen.
            BeginSignInMove(roster, migration, {}, retire_source,
                            base::BindOnce([](bool) {}));
            break;
          }
        }
      }));
}

}  // namespace

void MigrateWorkspaceSignIns(BrowserWindowInterface& source,
                             startup::WorkspaceRoster roster,
                             startup::WorkspaceSignInMigration migration,
                             base::OnceCallback<void(bool)> on_migrated) {
  SignInMoveWindow reopen{source.GetWeakPtr(),
                          startup::WorkspaceSessionForWindow(source),
                          source.GetProfile()->GetPath()};
  auto [started, refused] = base::SplitOnceCallback(std::move(on_migrated));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&RefreshSignInMigrationRoster, std::move(roster)),
          base::BindOnce(
              [](WorkspaceSignInMigration migration, SignInMoveWindow reopen,
                 base::OnceCallback<void(bool)> done,
                 std::optional<WorkspaceRoster> current) {
                if (!current || !reopen.current()) {
                  std::move(done).Run(false);
                  return;
                }
                BeginSignInMove(std::move(*current), std::move(migration),
                                std::move(reopen), /*retire_source=*/false,
                                std::move(done));
              },
              std::move(migration), std::move(reopen), std::move(started)))) {
    std::move(refused).Run(false);
  }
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
                ReconcileSignInMigrations(*roster);
                std::move(reply).Run(std::move(roster));
              },
              browser.GetWeakPtr(), std::move(session),
              std::move(task_reply)))) {
    std::move(refused_reply).Run(std::nullopt);
  }
}

base::UnguessableToken BeginWorkspaceSwitchRequest() {
  return RecordWorkspaceSwitchRequest(base::UnguessableToken::Create());
}

bool IsCurrentWorkspaceSwitchRequest(const base::UnguessableToken& request) {
  return !request.is_empty() &&
         GetWorkspaceFocusState().latest_switch_request == request;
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
  if (row == roster.rows.end()) {
    return;
  }
  if (auto* init = BrowserInitState::From(&source)) {
    init->ClearWorkspaceShortcut();
  }
  const auto focus_target = FocusTargetFor(roster, *row);
  auto& focus = GetWorkspaceFocusState();
  focus.latest_switch_request = {};
  focus.target = focus_target;
  auto& pending = PendingTargets();
  const auto existing = pending.find(focus_target);
  if (existing != pending.end() && existing->second) {
    existing->second =
        WorkspaceRequester{source.GetWeakPtr(), std::move(roster)};
    return;
  }
  const bool detach_pending = existing != pending.end();
  if (FocusOpenWorkspace(roster, *row, /*allow_profile_window=*/true) ||
      detach_pending) {
    return;
  }
  pending.emplace(focus_target,
                  WorkspaceRequester{source.GetWeakPtr(), roster});
  auto launch_source =
      base::BindRepeating(&CurrentSwitchRequester, focus_target);
  WorkspaceRow target = *row;
  ResolveSignInProfile(std::move(launch_source), std::move(roster),
                       std::move(target),
                       base::ScopedClosureRunner(base::BindOnce(
                           [](const WorkspaceFocusTarget& target) {
                             PendingTargets().erase(target);
                           },
                           focus_target)),
                       base::BindRepeating(
                           [](const WorkspaceFocusTarget& target) {
                             return GetWorkspaceFocusState().target == target;
                           },
                           focus_target));
}

std::optional<startup::AuthorizedWorkspaceDetach> AuthorizeWorkspaceDetach(
    BrowserWindowInterface& source,
    std::string request_id) {
  const auto session = startup::WorkspaceSessionForWindow(source);
  if (!session) {
    return std::nullopt;
  }
  return DetachLedger().Authorize(
      WindowSessionKey(source),
      startup::AuthorizedWorkspaceDetach{std::move(request_id),
                                         session->workspace()});
}

std::optional<startup::AuthorizedWorkspaceDetach> AuthorizedDetachForWindow(
    BrowserWindowInterface& source) {
  const auto session = startup::WorkspaceSessionForWindow(source);
  if (!session) {
    return std::nullopt;
  }
  return DetachLedger().Find(WindowSessionKey(source), session->workspace());
}

void SettleWorkspaceDetach(BrowserWindowInterface& source,
                           std::string_view request_id,
                           startup::WorkspaceDetachOutcome outcome) {
  DetachLedger().Settle(WindowSessionKey(source), request_id, outcome);
}

void ReadWorkspaceRosterForDetach(
    BrowserWindowInterface& source,
    base::OnceCallback<void(std::optional<WorkspaceRoster>)> callback) {
  auto session = WorkspaceSwitcherEnabled(source) && !source.IsDeleteScheduled()
                     ? startup::WorkspaceSessionForWindow(source)
                     : nullptr;
  auto authorized = session ? AuthorizedDetachForWindow(source) : std::nullopt;
  if (!authorized) {
    std::move(callback).Run(std::nullopt);
    return;
  }
  // The same custody the window was enrolled with, never the profile's own.
  auto owner = session->roster().login_owner;
  auto ticket = session->roster().ticket;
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
                 startup::AuthorizedWorkspaceDetach authorized,
                 base::OnceCallback<void(std::optional<WorkspaceRoster>)> reply,
                 std::optional<WorkspaceRoster> roster) {
                // Only the set may differ from the binding, and only for the
                // request this window already confirmed.
                if (!window || window->IsDeleteScheduled() || !roster ||
                    !WorkspaceSwitcherEnabled(*window) ||
                    startup::WorkspaceSessionForWindow(*window) != session ||
                    AuthorizedDetachForWindow(*window) != authorized ||
                    !startup::IsWorkspaceRosterEpochCurrent(*roster) ||
                    !IsSameRosterOwner(session->roster(), *roster)) {
                  std::move(reply).Run(std::nullopt);
                  return;
                }
                const auto row = std::ranges::find(
                    roster->rows, authorized.binding.id, &WorkspaceRow::id);
                if (row == roster->rows.end() ||
                    !startup::IsDetachRecoveryRow(authorized, *row)) {
                  std::move(reply).Run(std::nullopt);
                  return;
                }
                std::move(reply).Run(std::move(roster));
              },
              source.GetWeakPtr(), std::move(session), std::move(*authorized),
              std::move(task_reply)))) {
    std::move(refused_reply).Run(std::nullopt);
  }
}

namespace {

// Runs once the launch of the detached row finished or was abandoned. `done`
// settles the request and the menu hears the outcome first; the stale window
// closes only when a window on the new set is open, and otherwise keeps its
// confirmed request for a retry.
void FinishWorkspaceRelaunch(base::WeakPtr<BrowserWindowInterface> stale,
                             const WorkspaceRoster& roster,
                             const WorkspaceRow& target,
                             CapturedWorkspaceRelaunch relaunch,
                             base::OnceCallback<void(bool)> done) {
  auto* destination = FindOpenWorkspace(roster, target);
  if (!stale || stale->IsDeleteScheduled() || !destination ||
      destination == stale.get()) {
    std::move(done).Run(false);
    return;
  }
  std::move(relaunch).Run(
      *destination,
      base::BindOnce(
          [](base::WeakPtr<BrowserWindowInterface> stale,
             base::WeakPtr<BrowserWindowInterface> destination,
             base::OnceCallback<void(bool)> done, bool reopened) {
            reopened = reopened && stale && destination &&
                       !stale->IsDeleteScheduled() &&
                       !destination->IsDeleteScheduled() &&
                       destination->GetWindow();
            std::move(done).Run(reopened);
            if (!reopened || !stale || stale->IsDeleteScheduled() ||
                !stale->GetWindow()) {
              return;
            }
            if (destination && destination->GetWindow()) {
              destination->GetWindow()->Show();
              destination->GetWindow()->Activate();
              stale->GetWindow()->Close();
            }
          },
          stale, destination->GetWeakPtr(), std::move(done)));
}

void ReopenOnDetachedRow(base::WeakPtr<BrowserWindowInterface> window,
                         scoped_refptr<startup::WorkspaceWindowSession> session,
                         startup::DetachedSignInSet receipt,
                         CapturedWorkspaceRelaunch relaunch,
                         base::OnceCallback<void(bool)> done,
                         std::optional<WorkspaceRoster> roster) {
  if (!window || window->IsDeleteScheduled() || !roster ||
      startup::WorkspaceSessionForWindow(*window) != session ||
      !startup::IsWorkspaceRosterEpochCurrent(*roster) ||
      !IsSameRosterOwner(session->roster(), *roster)) {
    std::move(done).Run(false);
    return;
  }
  const auto row =
      std::ranges::find(roster->rows, receipt.workspace, &WorkspaceRow::id);
  if (row == roster->rows.end() ||
      !startup::IsDetachedWorkspaceRow(session->workspace(), *row, receipt)) {
    std::move(done).Run(false);
    return;
  }
  WorkspaceRow target = *row;
  if (FindOpenWorkspace(*roster, target)) {
    FinishWorkspaceRelaunch(window, *roster, target, std::move(relaunch),
                            std::move(done));
    return;
  }
  const auto key = FocusTargetFor(*roster, target);
  if (!PendingTargets().try_emplace(key, std::nullopt).second) {
    // Another launch of this row is running; a retry finds its window.
    std::move(done).Run(false);
    return;
  }
  // Runs when the launch finishes or is abandoned (every early return in
  // ResolveSignInProfile drops it).
  auto finish = base::ScopedClosureRunner(base::BindOnce(
      [](const WorkspaceFocusTarget& key,
         base::WeakPtr<BrowserWindowInterface> stale, WorkspaceRoster roster,
         WorkspaceRow target, CapturedWorkspaceRelaunch relaunch,
         base::OnceCallback<void(bool)> done) {
        PendingTargets().erase(key);
        FinishWorkspaceRelaunch(stale, roster, target, std::move(relaunch),
                                std::move(done));
      },
      key, window, *roster, target, std::move(relaunch), std::move(done)));
  ResolveSignInProfile(TrackLaunchSource(*window), std::move(*roster),
                       std::move(target), std::move(finish));
}

}  // namespace

void ReassignWorkspaceWindow(BrowserWindowInterface& source,
                             WorkspaceRoster roster,
                             std::string_view workspace_id,
                             std::string_view generation,
                             base::OnceCallback<void(bool)> done) {
  const auto session = startup::WorkspaceSessionForWindow(source);
  const auto row =
      std::ranges::find(roster.rows, workspace_id, &WorkspaceRow::id);
  if (!session || !CanUseWorkspaceRoster(source, roster, session.get()) ||
      row == roster.rows.end() || row->generation != generation ||
      row->id == session->workspace().id) {
    std::move(done).Run(false);
    return;
  }
  auto relaunch = CaptureWorkspaceWindowRelaunch(
      source,
      base::BindRepeating(
          [](base::WeakPtr<BrowserWindowInterface> source,
             scoped_refptr<startup::WorkspaceWindowSession> child) {
            return source && !source->IsDeleteScheduled() &&
                   WorkspaceSwitcherEnabled(*source) && child->current() &&
                   startup::WorkspaceSessionForWindow(*source) == child &&
                   !AuthorizedDetachForWindow(*source);
          },
          source.GetWeakPtr(), session));
  if (!relaunch) {
    std::move(done).Run(false);
    return;
  }
  const WorkspaceRow target = *row;
  const auto key = FocusTargetFor(roster, target);
  if (FindOpenWorkspace(roster, target)) {
    FinishWorkspaceRelaunch(source.GetWeakPtr(), roster, target,
                            std::move(relaunch), std::move(done));
    return;
  }
  if (!PendingTargets().try_emplace(key, std::nullopt).second) {
    std::move(done).Run(false);
    return;
  }
  auto finish = base::ScopedClosureRunner(base::BindOnce(
      [](WorkspaceFocusTarget key, base::WeakPtr<BrowserWindowInterface> stale,
         WorkspaceRoster roster, WorkspaceRow target,
         CapturedWorkspaceRelaunch relaunch,
         base::OnceCallback<void(bool)> done) {
        PendingTargets().erase(key);
        FinishWorkspaceRelaunch(stale, roster, target, std::move(relaunch),
                                std::move(done));
      },
      key, source.GetWeakPtr(), roster, target, std::move(relaunch),
      std::move(done)));
  ResolveSignInProfile(TrackLaunchSource(source), std::move(roster), target,
                       std::move(finish));
}

void ReopenWorkspaceAfterDetach(BrowserWindowInterface& source,
                                std::string request_id,
                                startup::DetachedSignInSet receipt,
                                base::OnceCallback<void(bool)> done) {
  // `done` runs exactly once on every path below, so this ends the round trip
  // of exactly this request id: kReopened forgets it, kReopenFailed keeps it
  // (no longer running) for an exact retry. A window closed meanwhile already
  // dropped its entry, so settling by key and id is a no-op then.
  const auto authorized = AuthorizedDetachForWindow(source);
  done = base::BindOnce(
      [](base::UnguessableToken key, std::string request_id,
         base::OnceCallback<void(bool)> done, bool reopened) {
        DetachLedger().Settle(
            key, request_id,
            reopened ? startup::WorkspaceDetachOutcome::kReopened
                     : startup::WorkspaceDetachOutcome::kReopenFailed);
        std::move(done).Run(reopened);
      },
      WindowSessionKey(source), request_id, std::move(done));
  auto session = startup::WorkspaceSessionForWindow(source);
  if (!session || !authorized || authorized->request_id != request_id ||
      !WorkspaceSwitcherEnabled(source) || source.IsDeleteScheduled() ||
      !startup::IsReceiptForDetach(authorized->binding, receipt)) {
    std::move(done).Run(false);
    return;
  }
  auto relaunch = CaptureWorkspaceWindowRelaunch(
      source,
      base::BindRepeating(
          [](base::WeakPtr<BrowserWindowInterface> source,
             scoped_refptr<startup::WorkspaceWindowSession> child,
             startup::AuthorizedWorkspaceDetach authorized,
             startup::DetachedSignInSet receipt) {
            return source && !source->IsDeleteScheduled() &&
                   WorkspaceSwitcherEnabled(*source) &&
                   startup::WorkspaceSessionForWindow(*source) == child &&
                   AuthorizedDetachForWindow(*source) == authorized &&
                   startup::IsReceiptForDetach(authorized.binding, receipt);
          },
          source.GetWeakPtr(), session, *authorized, receipt));
  if (!relaunch) {
    std::move(done).Run(false);
    return;
  }
  // The stale window's roster read is refused by CanUseWorkspaceRoster (its
  // row now has the new set), so read through the window's own custody.
  auto owner = session->roster().login_owner;
  auto ticket = session->roster().ticket;
  auto [task_done, refused_done] = base::SplitOnceCallback(std::move(done));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&startup::ReadWorkspaceRoster, std::move(owner),
                         std::move(ticket)),
          base::BindOnce(&ReopenOnDetachedRow, source.GetWeakPtr(),
                         std::move(session), std::move(receipt),
                         std::move(relaunch), std::move(task_done)))) {
    std::move(refused_done).Run(false);
  }
}

bool HandleWorkspaceAccelerator(BrowserWindowInterface& browser,
                                const ui::Accelerator& accelerator) {
  const auto key = accelerator.key_code();
  if (accelerator.modifiers() != ui::EF_CONTROL_DOWN || key < ui::VKEY_1 ||
      key > ui::VKEY_9 || !WorkspaceSwitcherEnabled(browser)) {
    return false;
  }
  auto* init = BrowserInitState::From(&browser);
  if (!init) {
    return false;
  }
  if (!accelerator.IsRepeat()) {
    const auto shortcut =
        RecordWorkspaceSwitchRequest(init->BeginWorkspaceShortcut());
    ReadWorkspaceMenu(
        browser,
        base::BindOnce(
            [](base::WeakPtr<BrowserWindowInterface> window,
               base::UnguessableToken shortcut, size_t index,
               std::optional<WorkspaceRoster> roster) {
              const auto* current_init =
                  window ? BrowserInitState::From(window.get()) : nullptr;
              if (!current_init ||
                  !current_init->IsCurrentWorkspaceShortcut(shortcut) ||
                  !IsCurrentWorkspaceSwitchRequest(shortcut) || !roster ||
                  index >= roster->rows.size()) {
                return;
              }
              std::string id = roster->rows[index].id;
              ActivateWorkspace(*window, std::move(*roster), std::move(id));
            },
            browser.GetWeakPtr(), shortcut,
            static_cast<size_t>(key - ui::VKEY_1)));
  }
  return true;
}

}  // namespace magican
