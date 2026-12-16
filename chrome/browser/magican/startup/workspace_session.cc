// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/workspace_session.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

#include "base/base64.h"
#include "base/check.h"
#include "base/containers/flat_set.h"
#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/magican/apps_owner/android_bootstrap_channel.h"
#include "chrome/browser/magican/apps_owner/spend_confirmation_key_mac.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/magican/startup/tape_branch_target.h"
#include "chrome/browser/magican/startup/workspace_shell_socket.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/magican_feed_first_url.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/browser_thread.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crypto/hash.h"
#include "crypto/secure_util.h"
#include "url/origin.h"

namespace magican::startup {
namespace {

constexpr char kAuthSession[] = "/api/magician/v2/auth/session";
constexpr char kWindowSession[] =
    "/api/magician/v2/auth/session/workspace-window";
constexpr char kBrowserSyncStatus[] = "/api/magician/v2/settings/browser-sync";
constexpr size_t kRosterLimit = 512;

class HostedViewOwner : public content::WebContentsUserData<HostedViewOwner> {
 public:
  ~HostedViewOwner() override { Retire(); }

  BrowserWindowInterface* window() const {
    return retired_ ? nullptr : window_.get();
  }

  base::CallbackListSubscription ObserveRetirement(base::RepeatingClosure cb) {
    DCHECK(!retired_);
    return on_retirement_.Add(std::move(cb));
  }

  void Retire() {
    if (!std::exchange(retired_, true)) {
      on_retirement_.Notify();
    }
  }

 private:
  friend class content::WebContentsUserData<HostedViewOwner>;
  HostedViewOwner(content::WebContents* contents,
                  BrowserWindowInterface& browser)
      : WebContentsUserData(*contents), window_(browser.GetWeakPtr()) {}

  const base::WeakPtr<BrowserWindowInterface> window_;
  base::RepeatingClosureList on_retirement_;
  bool retired_ = false;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(HostedViewOwner);

bool IsSlug(std::string_view value) {
  return !value.empty() && value.size() <= 32 &&
         std::ranges::all_of(value, [](char c) {
           return base::IsAsciiLower(c) || base::IsAsciiDigit(c) || c == '-' ||
                  c == '_';
         });
}

std::optional<credential::InboundHttp> Send(const CustodySession& session,
                                            std::string_view method,
                                            const GURL& url,
                                            std::string body) {
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
  credential::OutboundHttp request;
  request.method = std::string(method);
  request.url = url.spec();
  request.headers.emplace_back("authorization",
                               base::StrCat({"Bearer ", session.bearer()}));
  if (!body.empty()) {
    request.headers.emplace_back("content-type", "application/json");
    request.body = std::move(body);
    request.has_body = true;
  }
  auto reply = transport->Send(request);
  std::ranges::fill(request.headers.front().second, '\0');
  if (!reply.has_value()) {
    return std::nullopt;
  }
  return std::move(*reply);
}

std::optional<WorkspaceRow> ReadRow(
    const base::DictValue& row,
    std::string_view generation_key = "generation") {
  const auto* id = row.FindString("id");
  const auto* label = row.FindString("display_name");
  const auto* sign_in_set = row.FindString("sign_in_set");
  const auto color = row.FindInt("color_rgb");
  const auto* generation = row.FindString(generation_key);
  if (!generation || generation->empty() || generation->size() > 64 || !id ||
      !IsSlug(*id) || !label || label->empty() || label->size() > 512 ||
      !sign_in_set || !IsSlug(*sign_in_set) || !color || *color < 0 ||
      *color > 0xffffff) {
    return std::nullopt;
  }
  const auto* sync_profile = row.Find("sync_profile_id");
  if (sync_profile &&
      (!sync_profile->is_string() || sync_profile->GetString().size() > 128)) {
    return std::nullopt;
  }
  WorkspaceRow out{*id, *label, *sign_in_set, static_cast<uint32_t>(*color),
                   *generation};
  if (sync_profile) {
    out.sync_profile_id = sync_profile->GetString();
  }
  return out;
}

struct WindowEntry {
  base::FilePath profile_path;
  scoped_refptr<WorkspaceWindowSession> credential;
};

auto& WindowSessions() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  static base::NoDestructor<std::map<base::UnguessableToken, WindowEntry>> map;
  return *map;
}

auto& WorkspaceMetadataObservers() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  static base::NoDestructor<base::RepeatingCallbackList<void(
      const base::FilePath&, std::string_view)>>
      observers;
  return *observers;
}

void RevokeOnWorker(CustodySession session) {
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(3));
  LogoutCustodySession(session, *transport);
}

}  // namespace

base::CallbackListSubscription ObserveWorkspaceMetadata(
    WorkspaceMetadataObserver observer) {
  return WorkspaceMetadataObservers().Add(std::move(observer));
}

void NotifyWorkspaceMetadataChanged(const base::FilePath& login_profile_path,
                                    std::string_view workspace) {
  WorkspaceMetadataObservers().Notify(login_profile_path, workspace);
}

std::optional<WorkspaceRoster> ReadWorkspaceRoster(CustodyOwner login_owner,
                                                   CustodyTicket ticket) {
  auto roster = ReadWorkspaceRosterForRestore(std::move(login_owner),
                                              std::move(ticket), std::nullopt);
  return roster ? std::make_optional(std::move(*roster)) : std::nullopt;
}

bool IsWorkspaceRosterEpochCurrent(const WorkspaceRoster& roster) {
  return roster.ticket.current() &&
         roster.route_revision == settings::EngineRouteRevision();
}

bool IsWorkspaceRosterCurrent(const WorkspaceRoster& roster) {
  auto route = edge::ReadSelectedSettingsEngineRoute();
  return roster.ticket.current() && route && route->url == roster.engine &&
         route->revision == roster.route_revision;
}

WorkspaceMenuCreation CreateWorkspaceFromMenu(const WorkspaceRoster& roster,
                                              std::string body) {
  if (!IsWorkspaceRosterCurrent(roster) || body.empty() || body.size() > 4096) {
    return {};
  }
  auto login = ReadCustody(roster.login_owner, roster.engine);
  if (!login.has_value()) {
    return {};
  }
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
  auto scope = VerifyCustodySession(*login, *transport);
  if (!scope || scope->principal != roster.login_scope.principal ||
      scope->workspace != roster.login_scope.workspace ||
      !IsWorkspaceRosterCurrent(roster)) {
    return {};
  }
  auto reply =
      Send(*login, "POST", roster.engine.Resolve("/api/magician/v2/workspaces"),
           std::move(body));
  if (!reply || !IsWorkspaceRosterCurrent(roster)) {
    return {};
  }
  auto created = reply->status == 201 ? base::JSONReader::ReadDict(
                                            reply->body, base::JSON_PARSE_RFC)
                                      : std::nullopt;
  const auto* generation =
      created ? created->FindString("generation") : nullptr;
  return WorkspaceMenuCreation{reply->status, generation ? *generation : ""};
}

namespace {

std::optional<WorkspaceSignInMigration> ParseSignInMigration(
    const base::DictValue& value) {
  const auto* workspace = value.FindString("workspace");
  const auto* share_with = value.FindString("share_with");
  const auto* source_generation = value.FindString("workspace_generation");
  const auto* previous_set = value.FindString("previous_set");
  const auto* current_set = value.FindString("current_set");
  const auto* destination_generation =
      value.FindString("destination_generation");
  const auto* purge_after = value.FindString("purge_after");
  if (!workspace || !IsSlug(*workspace) || !share_with ||
      !IsSlug(*share_with) || *workspace == *share_with || !source_generation ||
      source_generation->empty() || !previous_set || !IsSlug(*previous_set) ||
      !current_set || !IsSlug(*current_set) || *previous_set == *current_set ||
      !destination_generation || destination_generation->empty() ||
      !purge_after || purge_after->empty()) {
    return std::nullopt;
  }
  return WorkspaceSignInMigration{200,
                                  *workspace,
                                  *share_with,
                                  *source_generation,
                                  *previous_set,
                                  *current_set,
                                  *destination_generation,
                                  *purge_after};
}

bool SignInConfirmationMatchesRows(const WorkspaceRoster& roster,
                                   std::string_view workspace_id,
                                   std::string_view share_with,
                                   const base::DictValue& confirmation) {
  const auto source =
      std::ranges::find(roster.rows, workspace_id, &WorkspaceRow::id);
  const auto target =
      std::ranges::find(roster.rows, share_with, &WorkspaceRow::id);
  if (source == roster.rows.end() || target == roster.rows.end() ||
      source == target ||
      confirmation.FindBool("confirm_retire_own_set") != true) {
    return false;
  }
  const auto* source_generation =
      confirmation.FindString("expected_source_generation");
  const auto* source_set = confirmation.FindString("expected_source_set");
  const auto* destination_generation =
      confirmation.FindString("expected_destination_generation");
  const auto* destination_set =
      confirmation.FindString("expected_destination_set");
  // The engine can replay an exact durable receipt when the source already
  // shares the target set. It still checks the original previous set.
  return source_generation && source_set && !source_set->empty() &&
         destination_generation && destination_set &&
         *source_set != *destination_set &&
         source->generation == *source_generation &&
         (source->sign_in_set == *source_set ||
          source->sign_in_set == *destination_set) &&
         target->generation == *destination_generation &&
         target->sign_in_set == *destination_set;
}

}  // namespace

bool WorkspaceSignInConfirmationMatchesRows(const WorkspaceRoster& roster,
                                            std::string_view workspace_id,
                                            std::string_view share_with,
                                            std::string_view body) {
  auto confirmation = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  return confirmation && SignInConfirmationMatchesRows(
                             roster, workspace_id, share_with, *confirmation);
}

bool WorkspaceSignInMigrationMatchesRows(
    const WorkspaceRoster& roster,
    const WorkspaceSignInMigration& migration) {
  const auto source =
      std::ranges::find(roster.rows, migration.workspace, &WorkspaceRow::id);
  const auto target =
      std::ranges::find(roster.rows, migration.share_with, &WorkspaceRow::id);
  return migration.status == 200 && source != roster.rows.end() &&
         target != roster.rows.end() && source != target &&
         !migration.previous_set.empty() && !migration.current_set.empty() &&
         migration.previous_set != migration.current_set &&
         !migration.workspace_generation.empty() &&
         !migration.destination_generation.empty() &&
         source->generation == migration.workspace_generation &&
         target->generation == migration.destination_generation &&
         source->sign_in_set == migration.current_set &&
         target->sign_in_set == migration.current_set &&
         std::ranges::none_of(roster.rows, [&](const WorkspaceRow& row) {
           return row.sign_in_set == migration.previous_set;
         });
}

WorkspaceSignInMigration ShareWorkspaceSignIns(const WorkspaceRoster& roster,
                                               std::string_view workspace_id,
                                               std::string_view share_with,
                                               std::string body) {
  if (!IsWorkspaceRosterCurrent(roster)) {
    return {};
  }
  const auto confirmation =
      base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  if (!confirmation || !SignInConfirmationMatchesRows(
                           roster, workspace_id, share_with, *confirmation)) {
    return {};
  }
  const auto previous_set = *confirmation->FindString("expected_source_set");
  const auto current_set =
      *confirmation->FindString("expected_destination_set");
  const auto source_generation =
      *confirmation->FindString("expected_source_generation");
  const auto destination_generation =
      *confirmation->FindString("expected_destination_generation");
  auto login = ReadCustody(roster.login_owner, roster.engine);
  if (!login) {
    return {};
  }
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
  if (VerifyCustodySession(*login, *transport) != roster.login_scope ||
      !IsWorkspaceRosterCurrent(roster)) {
    return {};
  }
  const auto reply =
      Send(*login, "POST",
           roster.engine.Resolve(base::StrCat(
               {"/api/magician/v2/workspaces/", workspace_id, "/sign-in-set"})),
           std::move(body));
  if (!reply || reply->status != 200 || !IsWorkspaceRosterCurrent(roster)) {
    return {};
  }
  const auto object =
      base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  const auto* receipt = object ? object->FindDict("migration") : nullptr;
  const auto migration =
      receipt ? ParseSignInMigration(*receipt) : std::nullopt;
  if (!migration || migration->workspace != workspace_id ||
      migration->share_with != share_with ||
      migration->previous_set != previous_set ||
      migration->current_set != current_set ||
      migration->workspace_generation != source_generation ||
      migration->destination_generation != destination_generation) {
    return {};
  }
  return *migration;
}

std::vector<WorkspaceSignInMigration> ReadWorkspaceSignInMigrations(
    const WorkspaceRoster& roster) {
  if (!IsWorkspaceRosterCurrent(roster)) {
    return {};
  }
  auto login = ReadCustody(roster.login_owner, roster.engine);
  if (!login) {
    return {};
  }
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
  if (VerifyCustodySession(*login, *transport) != roster.login_scope) {
    return {};
  }
  const auto reply = Send(
      *login, "GET",
      roster.engine.Resolve("/api/magician/v2/workspaces/sign-in-migrations"),
      {});
  const auto rows =
      reply && reply->status == 200
          ? base::JSONReader::Read(reply->body, base::JSON_PARSE_RFC)
          : std::nullopt;
  if (!rows || !rows->is_list() || !IsWorkspaceRosterCurrent(roster)) {
    return {};
  }
  std::vector<WorkspaceSignInMigration> migrations;
  for (const auto& row : rows->GetList()) {
    const auto* receipt = row.GetIfDict();
    if (auto migration =
            receipt ? ParseSignInMigration(*receipt) : std::nullopt) {
      migrations.push_back(std::move(*migration));
    }
  }
  return migrations;
}

std::optional<std::vector<WorkspaceTrashRow>> ReadWorkspaceTrashFromMenu(
    const WorkspaceRoster& roster) {
  if (!IsWorkspaceRosterCurrent(roster)) {
    return std::nullopt;
  }
  auto login = ReadCustody(roster.login_owner, roster.engine);
  if (!login.has_value()) {
    return std::nullopt;
  }
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
  auto scope = VerifyCustodySession(*login, *transport);
  if (!scope || *scope != roster.login_scope ||
      !IsWorkspaceRosterCurrent(roster)) {
    return std::nullopt;
  }
  auto reply =
      Send(*login, "GET",
           roster.engine.Resolve("/api/magician/v2/workspaces/trash"), {});
  if (!reply || reply->status != 200 || !IsWorkspaceRosterCurrent(roster)) {
    return std::nullopt;
  }
  auto object = base::JSONReader::Read(reply->body, base::JSON_PARSE_RFC);
  if (!object || !object->is_list() ||
      object->GetList().size() > kRosterLimit) {
    return std::nullopt;
  }
  std::vector<WorkspaceTrashRow> rows;
  for (const auto& entry : object->GetList()) {
    const auto* dictionary = entry.GetIfDict();
    const auto* workspace =
        dictionary ? dictionary->FindDict("workspace") : nullptr;
    auto row = workspace ? ReadRow(*workspace, "created_at") : std::nullopt;
    const auto* trashed_at =
        dictionary ? dictionary->FindString("trashed_at") : nullptr;
    const auto* purge_after =
        dictionary ? dictionary->FindString("purge_after") : nullptr;
    if (!row || row->id == "default" || !trashed_at || trashed_at->empty() ||
        trashed_at->size() > 64 || !purge_after || purge_after->empty() ||
        purge_after->size() > 64 ||
        std::ranges::any_of(rows, [&](const WorkspaceTrashRow& existing) {
          return existing.workspace.id == row->id;
        })) {
      return std::nullopt;
    }
    std::optional<std::string> transferred_to;
    if (const auto* value = dictionary->Find("sign_in_set_transferred_to")) {
      if (value->is_string()) {
        if (!IsSlug(value->GetString())) {
          return std::nullopt;
        }
        transferred_to = value->GetString();
      } else if (!value->is_none()) {
        return std::nullopt;
      }
    }
    rows.push_back(WorkspaceTrashRow{std::move(*row), *trashed_at, *purge_after,
                                     std::move(transferred_to)});
  }
  return rows;
}

WorkspaceMenuRestore RestoreWorkspaceFromMenu(const WorkspaceRoster& roster,
                                              std::string workspace_id,
                                              std::string expected_generation) {
  if (!IsWorkspaceRosterCurrent(roster) || !IsSlug(workspace_id) ||
      workspace_id == "default" || expected_generation.empty() ||
      expected_generation.size() > 64) {
    return {};
  }
  const auto active =
      std::ranges::find(roster.rows, workspace_id, &WorkspaceRow::id);
  if (active != roster.rows.end() &&
      active->generation == expected_generation) {
    return WorkspaceMenuRestore{200, expected_generation};
  }
  auto trash = ReadWorkspaceTrashFromMenu(roster);
  if (!trash) {
    return {};
  }
  const auto trashed =
      std::ranges::find_if(*trash, [&](const WorkspaceTrashRow& entry) {
        return entry.workspace.id == workspace_id;
      });
  if (trashed == trash->end() ||
      trashed->workspace.generation != expected_generation) {
    return WorkspaceMenuRestore{409, ""};
  }
  auto login = ReadCustody(roster.login_owner, roster.engine);
  auto body = base::WriteJson(
      base::DictValue().Set("expected_generation", expected_generation));
  if (!login.has_value() || !body) {
    return {};
  }
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
  auto scope = VerifyCustodySession(*login, *transport);
  if (!scope || *scope != roster.login_scope ||
      !IsWorkspaceRosterCurrent(roster)) {
    return {};
  }
  auto reply =
      Send(*login, "POST",
           roster.engine.Resolve(base::StrCat(
               {"/api/magician/v2/workspaces/", workspace_id, "/restore"})),
           std::move(*body));
  if (!reply || !IsWorkspaceRosterCurrent(roster)) {
    return {};
  }
  auto restored = reply->status == 200 ? base::JSONReader::ReadDict(
                                             reply->body, base::JSON_PARSE_RFC)
                                       : std::nullopt;
  auto row = restored ? ReadRow(*restored, "created_at") : std::nullopt;
  if (!row || *row != trashed->workspace) {
    return WorkspaceMenuRestore{reply->status, ""};
  }
  return WorkspaceMenuRestore{reply->status, expected_generation};
}

std::optional<DetachedSignInSet> ParseDetachedSignInSet(std::string_view body) {
  auto object = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  const auto* workspace = object ? object->FindString("workspace") : nullptr;
  const auto* generation = object ? object->FindString("generation") : nullptr;
  const auto* previous =
      object ? object->FindString("previous_sign_in_set") : nullptr;
  const auto* sign_in_set =
      object ? object->FindString("sign_in_set") : nullptr;
  if (!object || object->size() != 4 || !workspace || !IsSlug(*workspace) ||
      !generation || generation->empty() || generation->size() > 64 ||
      !previous || !IsSlug(*previous) || !sign_in_set ||
      !IsSlug(*sign_in_set) || *previous == *sign_in_set) {
    return std::nullopt;
  }
  return DetachedSignInSet{*workspace, *generation, *previous, *sign_in_set};
}

bool IsDetachedWorkspaceRow(const WorkspaceRow& before,
                            const WorkspaceRow& row,
                            const DetachedSignInSet& receipt) {
  return before.id == receipt.workspace && row.id == receipt.workspace &&
         before.generation == receipt.generation &&
         row.generation == receipt.generation &&
         before.sign_in_set == receipt.previous_sign_in_set &&
         row.sign_in_set == receipt.sign_in_set &&
         receipt.previous_sign_in_set != receipt.sign_in_set;
}

bool IsReceiptForDetach(const WorkspaceRow& binding,
                        const DetachedSignInSet& receipt) {
  return receipt.workspace == binding.id &&
         receipt.generation == binding.generation &&
         receipt.previous_sign_in_set == binding.sign_in_set &&
         receipt.sign_in_set != binding.sign_in_set;
}

std::optional<std::string> FreshSetRecoveryProfile(
    const WorkspaceRow& workspace,
    const base::DictValue& owner_status) {
  const auto matches_set = [&workspace](const base::DictValue* binding) {
    const auto* set = binding ? binding->FindString("sign_in_set") : nullptr;
    return set && *set == workspace.sign_in_set;
  };
  const auto matches_generation = [&workspace](const base::DictValue* binding) {
    const auto* generation =
        binding ? binding->FindString("workspace_generation") : nullptr;
    return generation && *generation == workspace.generation;
  };
  const auto* target = owner_status.FindDict("binding_target");
  const auto* profiles = owner_status.FindList("profiles");
  if (!matches_set(target) || !matches_generation(target) || !profiles) {
    return std::nullopt;
  }

  std::optional<std::string> resolved;
  for (const auto& value : *profiles) {
    const auto* profile = value.GetIfDict();
    const auto* id = profile ? profile->FindString("id") : nullptr;
    if (!id || id->empty()) {
      continue;
    }
    const auto* binding = profile->FindDict("sign_in_binding");
    if (workspace.sync_profile_id) {
      if (*id != *workspace.sync_profile_id) {
        continue;
      }
      if (!matches_set(binding)) {
        return std::nullopt;
      }
    } else if (!matches_set(binding) || !matches_generation(binding)) {
      continue;
    }

    const auto* members = profile->FindList("members");
    const bool local_member =
        members && std::ranges::any_of(*members, [](const base::Value& entry) {
          const auto* member = entry.GetIfDict();
          const auto* name = member ? member->FindString("member") : nullptr;
          return name && *name == "local";
        });
    if (!local_member || resolved) {
      return std::nullopt;
    }
    resolved = *id;
  }
  return resolved;
}

bool IsBoundWorkspaceRow(const WorkspaceRow& binding, const WorkspaceRow& row) {
  return row.id == binding.id && row.generation == binding.generation &&
         row.sign_in_set == binding.sign_in_set;
}

bool IsAuthorizedDetachRetry(const AuthorizedWorkspaceDetach& authorized,
                             std::string_view request_id,
                             std::string_view workspace,
                             std::string_view generation,
                             std::string_view sign_in_set) {
  return !authorized.request_id.empty() &&
         authorized.request_id == request_id &&
         authorized.binding.id == workspace &&
         authorized.binding.generation == generation &&
         authorized.binding.sign_in_set == sign_in_set;
}

bool IsDetachRecoveryRow(const AuthorizedWorkspaceDetach& authorized,
                         const WorkspaceRow& row) {
  return !authorized.request_id.empty() && row.id == authorized.binding.id &&
         row.generation == authorized.binding.generation;
}

WorkspaceDetachLedger::WorkspaceDetachLedger() = default;
WorkspaceDetachLedger::~WorkspaceDetachLedger() = default;

std::optional<AuthorizedWorkspaceDetach> WorkspaceDetachLedger::Authorize(
    const base::UnguessableToken& window,
    AuthorizedWorkspaceDetach request) {
  if (window.is_empty() || request.request_id.empty()) {
    return std::nullopt;
  }
  const auto it = requests_.find(window);
  if (it == requests_.end()) {
    AuthorizedWorkspaceDetach recorded = request;
    requests_.emplace(window, Entry{std::move(request), true});
    return recorded;
  }
  // Never overwrite an unresolved request: refuse while it runs (or if the
  // window somehow holds one for another binding), otherwise replay it.
  if (it->second.running || it->second.request.binding != request.binding) {
    return std::nullopt;
  }
  it->second.running = true;
  return it->second.request;
}

std::optional<AuthorizedWorkspaceDetach> WorkspaceDetachLedger::Find(
    const base::UnguessableToken& window,
    const WorkspaceRow& binding) const {
  const auto it = requests_.find(window);
  if (it == requests_.end() || it->second.request.binding != binding) {
    return std::nullopt;
  }
  return it->second.request;
}

bool WorkspaceDetachLedger::Settle(const base::UnguessableToken& window,
                                   std::string_view request_id,
                                   WorkspaceDetachOutcome outcome) {
  const auto it = requests_.find(window);
  if (it == requests_.end() || request_id.empty() ||
      it->second.request.request_id != request_id) {
    return false;
  }
  if (outcome == WorkspaceDetachOutcome::kRefused ||
      outcome == WorkspaceDetachOutcome::kReopened) {
    requests_.erase(it);
  } else {
    it->second.running = false;
  }
  return outcome == WorkspaceDetachOutcome::kReopened;
}

void WorkspaceDetachLedger::Forget(const base::UnguessableToken& window) {
  requests_.erase(window);
}

WorkspaceMenuDetach DetachWorkspaceSignInsFromMenu(
    const WorkspaceRoster& roster,
    std::string workspace_id,
    std::string request_id,
    std::string expected_generation,
    std::string expected_sign_in_set) {
  if (!IsWorkspaceRosterCurrent(roster) || !IsSlug(workspace_id) ||
      workspace_id == "default" ||
      !base::Uuid::ParseLowercase(request_id).is_valid() ||
      expected_generation.empty() || expected_generation.size() > 64 ||
      !IsSlug(expected_sign_in_set)) {
    return {};
  }
  auto body =
      base::WriteJson(base::DictValue()
                          .Set("request_id", request_id)
                          .Set("expected_generation", expected_generation)
                          .Set("expected_sign_in_set", expected_sign_in_set));
  auto login = ReadCustody(roster.login_owner, roster.engine);
  if (!body || !login.has_value()) {
    return {};
  }
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
  auto scope = VerifyCustodySession(*login, *transport);
  if (!scope || *scope != roster.login_scope ||
      !IsWorkspaceRosterCurrent(roster)) {
    return {};
  }
  auto reply = Send(*login, "POST",
                    roster.engine.Resolve(
                        base::StrCat({"/api/magician/v2/workspaces/",
                                      workspace_id, "/sign-in-set/detach"})),
                    std::move(*body));
  if (!reply || !IsWorkspaceRosterCurrent(roster)) {
    return {};
  }
  WorkspaceMenuDetach result{reply->status, std::nullopt};
  if (reply->status == 200) {
    result.receipt = ParseDetachedSignInSet(reply->body);
    if (!result.receipt || result.receipt->workspace != workspace_id) {
      return WorkspaceMenuDetach{502, std::nullopt};
    }
  }
  return result;
}

WorkspaceWindowSession::WorkspaceWindowSession(WorkspaceRoster roster,
                                               WorkspaceRow workspace,
                                               CustodySession session)
    : roster_(std::move(roster)),
      workspace_(std::move(workspace)),
      session_(std::move(session)) {}

WorkspaceWindowSession::~WorkspaceWindowSession() {
  base::ThreadPool::PostTask(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
      base::BindOnce(&RevokeOnWorker, std::move(session_)));
}

std::unique_ptr<WorkspaceShellSocket> WorkspaceWindowSession::OpenShellSocket(
    std::string_view cursor) const {
  if (!current() || !IsWorkspaceRosterCurrent(roster_) || cursor.size() > 512 ||
      !std::ranges::all_of(cursor, [](char c) {
        return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_';
      })) {
    return nullptr;
  }
  return WorkspaceShellSocket::Open(roster_.engine, session_.bearer(), cursor);
}

bool WorkspaceWindowSession::current() const {
  return IsWorkspaceRosterEpochCurrent(roster_) &&
         session_.expiry() > base::Time::Now();
}

namespace {

std::optional<credential::InboundHttp> SendPairedProductApproval(
    const CustodySession& login,
    std::string_view request_id,
    std::string_view decision,
    base::FunctionRef<bool()> current) {
  constexpr std::string_view kRequests =
      "/api/magician/v2/settings/paired-product/requests";
  const bool read = request_id.empty() && decision.empty();
  if ((!read && (!base::Uuid::ParseLowercase(request_id).is_valid() ||
                 (decision != "approve" && decision != "approve_chat_write" &&
                  decision != "deny" && decision != "revoke"))) ||
      !current()) {
    return std::nullopt;
  }
  auto body =
      read ? std::make_optional(std::string())
           : base::WriteJson(base::DictValue().Set("decision", decision));
  if (!body) {
    return std::nullopt;
  }
  const auto target =
      login.engine().Resolve(read ? std::string(kRequests)
                                  : base::StrCat({kRequests, "/", request_id}));
  auto reply = Send(login, read ? "GET" : "POST", target, std::move(*body));
  return current() ? std::move(reply) : std::nullopt;
}

}  // namespace

std::optional<credential::InboundHttp> RequestPersonalPairedProductApproval(
    const CustodyOwner& owner,
    const CustodyTicket& ticket,
    const Scope& scope,
    const BearerTag& tag,
    uint64_t route_revision,
    const GURL& engine,
    std::string_view request_id,
    std::string_view decision,
    base::FunctionRef<bool()> document_current) {
  const auto current = [&] {
    const auto route = edge::ReadSelectedSettingsEngineRoute();
    return ticket.current() && document_current() && route &&
           route->revision == route_revision && route->url == engine;
  };
  if (scope.workspace != "default" ||
      !chrome::IsDevLoopbackMagicanUrl(engine) || !current()) {
    return std::nullopt;
  }
  const auto login = ReadCustody(owner, engine);
  if (!login) {
    return std::nullopt;
  }
  const auto actual_tag = crypto::hash::Sha256(login->bearer());
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
  if (!crypto::SecureMemEqual(base::as_byte_span(actual_tag),
                              base::as_byte_span(tag)) ||
      VerifyCustodySession(*login, *transport) != scope) {
    return std::nullopt;
  }
  return SendPairedProductApproval(*login, request_id, decision, current);
}

std::optional<credential::InboundHttp>
WorkspaceWindowSession::RequestPairedProductApproval(
    std::string_view request_id,
    std::string_view decision,
    base::FunctionRef<bool()> document_current) const {
  const auto live = [&] {
    return document_current() && current() && IsWorkspaceRosterCurrent(roster_);
  };
  if (!live() || !chrome::IsDevLoopbackMagicanUrl(session_.engine())) {
    return std::nullopt;
  }
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
  if (!VerifyCustodyWorkspaceBinding(
          session_, *transport,
          Scope{roster_.login_scope.principal, workspace_.id},
          workspace_.sign_in_set, workspace_.generation)) {
    return std::nullopt;
  }
  return SendPairedProductApproval(session_, request_id, decision, live);
}

std::optional<credential::InboundHttp> RequestPersonalTapeBranch(
    const CustodyOwner& owner,
    const CustodyTicket& ticket,
    const Scope& scope,
    const BearerTag& tag,
    uint64_t route_revision,
    std::string_view execution,
    std::string_view observation,
    std::string body) {
  const auto path = TapeBranchPath(execution, observation);
  const auto engine = edge::ReadSelectedSettingsEngineRoute();
  if (path.empty() || body.empty() || body.size() > 8192 || !engine ||
      !chrome::IsDevLoopbackMagicanUrl(engine->url) ||
      engine->revision != route_revision || !ticket.current()) {
    return std::nullopt;
  }
  const auto login = ReadCustody(owner, engine->url);
  if (!login) {
    return std::nullopt;
  }
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
  const auto live = [&] {
    const auto route = edge::ReadSelectedSettingsEngineRoute();
    return ticket.current() && route && route->revision == route_revision &&
           route->url == engine->url;
  };
  const auto actual_tag = crypto::hash::Sha256(login->bearer());
  if (!crypto::SecureMemEqual(base::as_byte_span(actual_tag),
                              base::as_byte_span(tag)) ||
      VerifyCustodySession(*login, *transport) != scope || !live()) {
    return std::nullopt;
  }
  auto reply = Send(*login, "POST", engine->url.Resolve(path), std::move(body));
  return live() ? std::move(reply) : std::nullopt;
}

std::optional<credential::InboundHttp>
WorkspaceWindowSession::RequestTapeBranch(uint64_t route_revision,
                                          std::string_view execution,
                                          std::string_view observation,
                                          std::string body,
                                          const CustodyLiveness& source) const {
  const auto path = TapeBranchPath(execution, observation);
  const auto live = [&] {
    const auto route = edge::ReadSelectedSettingsEngineRoute();
    return source.data.load() && current() &&
           IsWorkspaceRosterCurrent(roster_) && route &&
           route->revision == route_revision && route->url == roster_.engine;
  };
  if (path.empty() || body.empty() || body.size() > 8192 ||
      !chrome::IsDevLoopbackMagicanUrl(roster_.engine) || !live()) {
    return std::nullopt;
  }
  auto reply =
      Send(session_, "POST", roster_.engine.Resolve(path), std::move(body));
  return live() ? std::move(reply) : std::nullopt;
}

std::optional<credential::InboundHttp> WorkspaceWindowSession::Request(
    std::string_view method,
    std::string_view path,
    std::string body,
    const CustodyLiveness* source) const {
  const GURL target = roster_.engine.Resolve(path);
  if (!current() || !IsWorkspaceRosterCurrent(roster_) || path.size() > 4096 ||
      body.size() > credential::kMaxRequestFrameBytes ||
      !path.starts_with("/api/magician/v2/") ||
      !target.path().starts_with("/api/magician/v2/") || target.has_ref() ||
      target.path().find('%') != std::string_view::npos ||
      target.path().find("//") != std::string_view::npos ||
      !url::Origin::Create(roster_.engine).IsSameOriginWith(target) ||
      (target.path().starts_with("/api/magician/v2/auth/") &&
       (target.path() != kAuthSession || method != "GET")) ||
      (method != "GET" && method != "POST" && method != "PUT" &&
       method != "PATCH" && method != "DELETE")) {
    return std::nullopt;
  }
  if (source && !source->data.load()) {
    return std::nullopt;
  }
  auto reply = Send(session_, method, target, std::move(body));
  return (!source || source->data.load()) && current() &&
                 IsWorkspaceRosterCurrent(roster_)
             ? std::move(reply)
             : std::nullopt;
}

std::optional<credential::InboundHttp>
WorkspaceWindowSession::RequestStartupQueue(
    std::string_view method,
    std::string_view path,
    std::string body,
    base::RepeatingCallback<bool()> document_current) const {
  const auto admit = base::BindRepeating(
      [](scoped_refptr<const WorkspaceWindowSession> window, bool retiring,
         const base::RepeatingCallback<bool()>& document) {
        return (retiring || window->startup_queue_live_.load()) &&
               window->current() &&
               IsWorkspaceRosterCurrent(window->roster()) &&
               (!document || document.Run());
      },
      base::WrapRefCounted(this),
      path == "/api/magician/v2/startup/workspace/retire",
      std::move(document_current));
  return SendWorkspaceQueueHttp(
      session_, Scope{roster_.login_scope.principal, workspace_.id}, method,
      path, std::move(body), admit);
}

void WorkspaceWindowSession::RetireStartupQueueTransport() {
  startup_queue_live_.store(false);
}

WorkspaceQueueAccess WorkspaceWindowSession::StartupQueueAccess() const {
  auto window = base::WrapRefCounted(this);
  return {
      base::BindRepeating(&WorkspaceWindowSession::RequestStartupQueue, window),
      base::BindRepeating(
          [](scoped_refptr<const WorkspaceWindowSession> owner,
             base::RepeatingCallback<bool()> document)
              -> WorkspaceQueueTransport {
            if (!owner->startup_queue_live_.load() || !owner->current() ||
                !document.Run()) {
              return {};
            }
            auto roster = ReadWorkspaceRosterForRestore(
                owner->roster_.login_owner, owner->roster_.ticket,
                owner->roster_.route_revision);
            if (!roster || roster->engine != owner->roster_.engine ||
                roster->login_scope != owner->roster_.login_scope ||
                !owner->startup_queue_live_.load() || !document.Run()) {
              return {};
            }
            const auto row = std::ranges::find(
                roster->rows, owner->workspace_.id, &WorkspaceRow::id);
            if (row == roster->rows.end() ||
                row->sign_in_set != owner->workspace_.sign_in_set ||
                row->generation != owner->workspace_.generation) {
              return {};
            }
            auto child = MintWorkspaceWindowSession(std::move(*roster),
                                                    owner->workspace_.id);
            if (!child || !owner->startup_queue_live_.load() ||
                !owner->current() || !document.Run()) {
              return {};
            }
            return base::BindRepeating(
                [](scoped_refptr<const WorkspaceWindowSession> owner,
                   scoped_refptr<WorkspaceWindowSession> child,
                   std::string_view method, std::string_view path,
                   std::string body, base::RepeatingCallback<bool()> source) {
                  auto admit = base::BindRepeating(
                      [](scoped_refptr<const WorkspaceWindowSession> owner,
                         bool retiring,
                         const base::RepeatingCallback<bool()>& source) {
                        return (retiring ||
                                owner->startup_queue_live_.load()) &&
                               (!source || source.Run());
                      },
                      owner,
                      path == "/api/magician/v2/startup/workspace/retire",
                      std::move(source));
                  return child->RequestStartupQueue(
                      method, path, std::move(body), std::move(admit));
                },
                std::move(owner), std::move(child));
          },
          std::move(window))};
}

namespace {

MacSpendOutcome ConfirmMacSpend(const CustodySession& session,
                                const Scope& scope,
                                std::string_view approval_id,
                                bool legacy_checkout_only,
                                base::FunctionRef<bool()> still_current,
                                ConfirmMacPaymentReview confirm_review) {
  constexpr MacSpendOutcome refused = MacSpendOutcome::kRefused;
  const auto origin = url::Origin::Create(session.engine());
  if (!base::Uuid::ParseLowercase(approval_id).is_valid() || origin.opaque() ||
      !chrome::IsDevLoopbackMagicanUrl(session.engine())) {
    return refused;
  }

  std::optional<int> payment_review_version;
  const auto exchange = [&](base::DictValue operation,
                            std::optional<std::string_view> launch) {
    return runtime::ExchangeMacSpendFrame(
        origin.Serialize(), session.bearer(), std::move(operation), launch,
        apps_owner::VerifySignedMagicianSocketPeer, still_current,
        payment_review_version);
  };
  const auto read_review =
      [](const std::optional<runtime::MacSpendFrameReply>& reply)
      -> const base::DictValue* {
    const auto* value = reply ? reply->body.FindDict("value") : nullptr;
    return value ? value->FindDict("review") : nullptr;
  };
  const auto review_operation = [&] {
    return base::DictValue()
        .Set("operation", "review")
        .Set("approval_id", approval_id);
  };
  auto review_reply = exchange(review_operation(), std::nullopt);
  const auto* review = read_review(review_reply);
  const auto* review_error =
      review_reply ? review_reply->body.FindString("error") : nullptr;
  if (!review && review_error && still_current()) {
    // Old checkout engines do not recognize this field. Only retry when the
    // verified engine names the required review version for this launch.
    if (*review_error == "payment_review_version_required") {
      payment_review_version = 1;
    } else if (*review_error == "page_payment_review_version_required") {
      payment_review_version = 2;
    }
  }
  if (payment_review_version) {
    auto versioned = exchange(review_operation(), review_reply->launch);
    review_reply = std::move(versioned);
    review = read_review(review_reply);
  }
  const auto* amount = review ? review->FindString("amount_minor") : nullptr;
  const auto* currency = review ? review->FindString("currency") : nullptr;
  const auto* plan_hash = review ? review->FindString("plan_hash") : nullptr;
  const auto* step_id = review ? review->FindString("step_id") : nullptr;
  const auto* execution_id =
      review ? review->FindString("execution_id") : nullptr;
  const auto* capture = review ? review->FindString("capture_id") : nullptr;
  const auto live_checkout =
      review ? review->FindBool("live_checkout") : std::nullopt;
  uint64_t amount_minor = 0;
  if (!review || !amount || !base::StringToUint64(*amount, &amount_minor) ||
      amount_minor == 0 || !currency || !plan_hash || !step_id ||
      !execution_id || execution_id->empty() ||
      (legacy_checkout_only && !payment_review_version &&
       live_checkout != true) ||
      !still_current()) {
    return refused;
  }

  std::optional<apps_owner::SpendPaymentPayee> payee;
  if (payment_review_version) {
    const auto* payment = review->FindDict("payment");
    const auto* payee_id = payment ? payment->FindString("payee_id") : nullptr;
    const auto* display =
        payment ? payment->FindString("display_name") : nullptr;
    const auto scale =
        payment ? payment->FindInt("amount_scale") : std::nullopt;
    const bool read_from_page = payment_review_version == 2;
    const auto* source = payment ? payment->FindString("source") : nullptr;
    if (!payment || payment->size() != (read_from_page ? 4u : 3u) ||
        (read_from_page && (!source || *source != "page_read")) ||
        live_checkout != false || !capture || capture->empty() || !payee_id ||
        !display || !scale || *scale < 0 || *scale > 4) {
      return refused;
    }
    payee.emplace(*payee_id, *display, static_cast<uint32_t>(*scale),
                  read_from_page);
    const auto formatted = apps_owner::FormatSpendPaymentAmount(
        amount_minor, *currency, payee->amount_scale);
    if (formatted.empty() || !apps_owner::IsValidSpendPaymentPayee(*payee) ||
        !confirm_review(formatted, payee->display_name,
                        payee->read_from_page) ||
        !still_current()) {
      return refused;
    }
  } else if (review->Find("payment")) {
    return refused;
  }

  const auto key = apps_owner::EnrollSpendConfirmationKeyForThisMac(
      /*allow_device_password=*/payment_review_version.has_value());
  if (!key.has_value() || !still_current()) {
    return refused;
  }
  auto prepared = exchange(base::DictValue()
                               .Set("operation", "prepare")
                               .Set("approval_id", approval_id)
                               .Set("key_id", key->id)
                               .Set("public_key_spki", key->public_key_spki),
                           review_reply->launch);
  const auto* issued = prepared ? prepared->body.FindDict("value") : nullptr;
  const auto* device = issued ? issued->FindString("device_id") : nullptr;
  const auto* key_id = issued ? issued->FindString("key_id") : nullptr;
  const auto* challenge = issued ? issued->FindDict("challenge") : nullptr;
  const auto* challenge_id =
      challenge ? challenge->FindString("challenge_id") : nullptr;
  const auto* encoded =
      challenge ? challenge->FindString("canonical_bytes_b64") : nullptr;
  const auto expiry =
      challenge ? challenge->FindDouble("expires_at_ms") : std::nullopt;
  const double now_ms = base::Time::Now().InMillisecondsSinceUnixEpoch();
  std::string bytes;
  if (!challenge_id || !base::Uuid::ParseLowercase(*challenge_id).is_valid() ||
      !device || *device != base::StrCat({"local-mac:", key->id}) || !key_id ||
      *key_id != key->id || !expiry || *expiry <= now_ms ||
      *expiry > now_ms + base::Minutes(2).InMilliseconds() || !encoded ||
      !base::Base64Decode(*encoded, &bytes) || !still_current()) {
    return refused;
  }
  const apps_owner::SpendConfirmationBinding binding{
      .principal = scope.principal,
      .workspace = scope.workspace,
      .device_id = *device,
      .enrolled_key_id = key->id,
      .approval_id = approval_id,
      .plan_hash = *plan_hash,
      .step_id = *step_id,
      .execution_id = std::string_view(*execution_id),
      .capture_id =
          capture ? std::optional<std::string_view>(*capture) : std::nullopt,
      .reviewed_amount_minor = amount_minor,
      .reviewed_currency = *currency,
      .expires_at = base::Time::FromMillisecondsSinceUnixEpoch(*expiry),
      .payment = std::move(payee),
  };
  const auto signature = apps_owner::SignSpendConfirmationForThisMac(
      base::as_byte_span(bytes), binding, still_current);
  if (!signature.has_value() || !still_current()) {
    return refused;
  }
  const auto confirm = [&] {
    return exchange(base::DictValue()
                        .Set("operation", "confirm")
                        .Set("approval_id", approval_id)
                        .Set("key_id", key->id)
                        .Set("challenge_id", *challenge_id)
                        .Set("signature_b64", base::Base64Encode(*signature)),
                    review_reply->launch);
  };
  auto result = confirm();
  if (!result && still_current()) {
    // A lost reply may have committed. Retry the same signed assertion
    // against the same launch to recover its receipt, never a new challenge.
    result = confirm();
  }
  if (!result) {
    return MacSpendOutcome::kUnconfirmed;
  }
  const auto* settled = result->body.FindDict("value");
  const auto* receipt = settled ? settled->FindDict("receipt") : nullptr;
  if (receipt) {
    const auto* receipt_approval = receipt->FindString("approval_id");
    const auto* receipt_challenge = receipt->FindString("challenge_id");
    const auto* receipt_key = receipt->FindString("key_id");
    if (receipt_approval && *receipt_approval == approval_id &&
        receipt_challenge && *receipt_challenge == *challenge_id &&
        receipt_key && *receipt_key == key->id) {
      return MacSpendOutcome::kCommitted;
    }
  }
  return MacSpendOutcome::kUnconfirmed;
}

}  // namespace

MacSpendOutcome WorkspaceWindowSession::ConfirmSpendWithTouchId(
    std::string_view approval_id,
    base::FunctionRef<bool()> document_current,
    ConfirmMacPaymentReview confirm_review) const {
  return ConfirmMacSpend(
      session_, {roster_.login_scope.principal, workspace_.id}, approval_id,
      /*legacy_checkout_only=*/false,
      [&] {
        return document_current() && current() &&
               IsWorkspaceRosterCurrent(roster_);
      },
      confirm_review);
}

MacSpendOutcome ConfirmPersonalSpendWithTouchId(
    const CustodyOwner& owner,
    const CustodyTicket& ticket,
    const Scope& scope,
    const BearerTag& tag,
    uint64_t route_revision,
    std::string_view approval_id,
    base::FunctionRef<bool()> document_current,
    ConfirmMacPaymentReview confirm_review) {
  constexpr MacSpendOutcome refused = MacSpendOutcome::kRefused;
  const auto route = edge::ReadSelectedSettingsEngineRoute();
  if (scope.workspace != "default" || !route ||
      route->revision != route_revision ||
      !chrome::IsDevLoopbackMagicanUrl(route->url) || !ticket.current() ||
      !document_current()) {
    return refused;
  }
  const auto login = ReadCustody(owner, route->url);
  if (!login) {
    return refused;
  }
  const auto actual_tag = crypto::hash::Sha256(login->bearer());
  if (!crypto::SecureMemEqual(base::as_byte_span(actual_tag),
                              base::as_byte_span(tag))) {
    return refused;
  }
  // The signed engine verifies the saved native grant on the enrollment
  // socket. Do not send a second copy of its bearer to a loopback HTTP peer.
  return ConfirmMacSpend(
      *login, scope, approval_id, /*legacy_checkout_only=*/true,
      [&] {
        const auto selected = edge::ReadSelectedSettingsEngineRoute();
        return ticket.current() && document_current() &&
               login->expiry() > base::Time::Now() && selected &&
               selected->revision == route_revision &&
               selected->url == route->url;
      },
      confirm_review);
}

std::optional<PrincipalThemePreference> RequestPrincipalTheme(
    CustodyOwner owner,
    CustodyTicket ticket,
    uint64_t route_revision,
    std::optional<std::string> theme) {
  auto route = edge::ReadSelectedSettingsEngineRoute();
  if (!route || route->revision != route_revision || !ticket.current() ||
      !url::Origin::Create(route->url)
           .IsSameOriginWith(GURL(chrome::kMagicanEngineOrigin))) {
    return std::nullopt;
  }
  const auto current = [&] {
    return ticket.current() &&
           settings::EngineRouteRevision() == route_revision;
  };
  auto login = ReadCustody(owner, route->url);
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(3));
  if (!login || !transport || !VerifyCustodySession(*login, *transport) ||
      !current()) {
    return std::nullopt;
  }
  constexpr char kPath[] = "/api/magician/v2/you/preferences";
  auto body = theme ? base::WriteJson(base::DictValue().Set("theme", *theme))
                    : std::optional<std::string>(std::in_place);
  if (!body) {
    return std::nullopt;
  }
  auto reply = Send(*login, theme ? "PUT" : "GET", route->url.Resolve(kPath),
                    std::move(*body));
  if (!current() || !reply || reply->status != 200 ||
      reply->body.size() > 4096) {
    return std::nullopt;
  }
  auto result = base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  const std::string* id = result ? result->FindString("theme") : nullptr;
  auto saved = result ? result->FindBool("saved") : std::nullopt;
  if (!id || id->empty() || id->size() > 64 || !saved) {
    return std::nullopt;
  }
  const std::string* look = result->FindString("look");
  return PrincipalThemePreference{
      *id, *saved,
      look && (*look == "standard" || *look == "terminal")
          ? std::make_optional(*look)
          : std::nullopt};
}

base::DictValue ReadPageMemoryForAddress(const WorkspaceRoster& roster,
                                         const WorkspaceWindowSession* session,
                                         base::DictValue address,
                                         base::TimeTicks expiry,
                                         const CustodyLiveness& liveness,
                                         bool include_note_count) {
  const auto current = [&] {
    return liveness.data.load() && base::TimeTicks::Now() < expiry &&
           (!session || session->current()) && IsWorkspaceRosterCurrent(roster);
  };
  if (!current()) {
    return {};
  }

  std::optional<CustodySession> personal_login;
  if (!session) {
    if (roster.login_scope.workspace != "default") {
      return {};
    }
    auto login = ReadCustody(roster.login_owner, roster.engine);
    auto transport =
        credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(3));
    if (!login || !transport ||
        VerifyCustodySession(*login, *transport) != roster.login_scope ||
        !current()) {
      return {};
    }
    personal_login.emplace(std::move(*login));
  }

  const auto request =
      [&](std::string_view path, const base::DictValue& body,
          size_t byte_limit) -> std::optional<base::DictValue> {
    auto encoded = base::WriteJson(body);
    if (!encoded || !current()) {
      return std::nullopt;
    }
    auto reply = session
                     ? session->Request("POST", path, std::move(*encoded))
                     : Send(*personal_login, "POST",
                            roster.engine.Resolve(path), std::move(*encoded));
    if (!current() || !reply || reply->status != 200 ||
        reply->body.size() > byte_limit) {
      return std::nullopt;
    }
    return base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  };

  constexpr char kNotesPath[] = "/api/magician/v2/notes/page";
  constexpr size_t kMaxResponseBytes = 512 * 1024;
  base::DictValue projection;
  if (auto notes = request(kNotesPath, address, kMaxResponseBytes)) {
    projection.Set("notes", std::move(*notes));
  }
  if (include_note_count) {
    auto count =
        request(kNotesPath, address.Clone().Set("countOnly", true), 128);
    if (count && count->size() == 1) {
      const auto value = count->FindInt("noteCount");
      if (value && *value >= 0) {
        projection.Set("noteCount", *value);
      }
    }
  }
  if (auto threads = request("/api/magician/v2/chat/page-thread",
                             base::DictValue()
                                 .Set("address", std::move(address))
                                 .Set("start", false),
                             kMaxResponseBytes)) {
    projection.Set("threads", std::move(*threads));
  }
  return current() ? std::move(projection) : base::DictValue();
}

std::optional<credential::InboundHttp> ReadPersonalWorkspaceSyncStatus(
    const WorkspaceRoster& roster) {
  if (roster.login_scope.workspace != "default" ||
      !IsWorkspaceRosterCurrent(roster)) {
    return std::nullopt;
  }
  auto login = ReadCustody(roster.login_owner, roster.engine);
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
  if (!login || !transport ||
      VerifyCustodySession(*login, *transport) != roster.login_scope ||
      !IsWorkspaceRosterCurrent(roster)) {
    return std::nullopt;
  }
  auto reply =
      Send(*login, "GET", roster.engine.Resolve(kBrowserSyncStatus), {});
  return IsWorkspaceRosterCurrent(roster) ? std::move(reply) : std::nullopt;
}

std::optional<credential::InboundHttp> ReadPersonalPreviewListener(
    const WorkspaceRoster& roster,
    const GURL& endpoint) {
  if (roster.login_scope.workspace != "default" ||
      endpoint.path() != "/api/magician/v2/vibedev/preview/listener" ||
      !endpoint.has_query() || endpoint.has_ref() || endpoint.has_username() ||
      endpoint.has_password() ||
      !url::Origin::Create(roster.engine).IsSameOriginWith(endpoint) ||
      !IsWorkspaceRosterCurrent(roster)) {
    return std::nullopt;
  }
  auto login = ReadCustody(roster.login_owner, roster.engine);
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(3));
  if (!login || !transport ||
      VerifyCustodySession(*login, *transport) != roster.login_scope ||
      !IsWorkspaceRosterCurrent(roster)) {
    return std::nullopt;
  }
  auto reply = Send(*login, "GET", endpoint, {});
  return IsWorkspaceRosterCurrent(roster) ? std::move(reply) : std::nullopt;
}

namespace {

bool ValidForgetGeneration(std::string_view generation) {
  return generation.size() == 64 && std::ranges::all_of(generation, [](char c) {
           return c >= '!' && c <= '~';
         });
}

bool StaleCircleDevice(std::optional<double> contact) {
  return !contact ||
         (std::isfinite(*contact) && *contact > 0 &&
          std::floor(*contact) == *contact &&
          *contact < base::Time::Now().InMillisecondsSinceUnixEpoch() -
                         base::Days(30).InMilliseconds());
}

}  // namespace

std::optional<base::ListValue> ProjectCircleInstallRows(
    const base::DictValue& roster,
    const Scope& scope) {
  const auto* principal = roster.FindString("principal");
  const auto* workspace = roster.FindString("workspace");
  const auto* devices = roster.FindList("devices");
  if (!principal || *principal != scope.principal || !workspace ||
      *workspace != scope.workspace || !devices) {
    return std::nullopt;
  }

  base::ListValue installs;
  for (const auto& row : *devices) {
    const auto* device = row.GetIfDict();
    if (!device) {
      continue;
    }
    const auto* owner = device->FindString("principal");
    const auto* owner_workspace = device->FindString("workspace");
    const auto* kind = device->FindString("client_kind");
    const auto* id = device->FindString("device_id");
    const auto* label = device->FindString("label");
    if (!owner || *owner != scope.principal || !owner_workspace ||
        *owner_workspace != scope.workspace || !kind || *kind != "desktop" ||
        !id || id->empty() || !label || label->empty()) {
      continue;
    }
    auto install = base::DictValue()
                       .Set("client_kind", *kind)
                       .Set("device_id", *id)
                       .Set("label", *label);
    if (const auto* seen = device->Find("last_seen_ms");
        seen && seen->GetIfDouble().value_or(0) > 0) {
      install.Set("last_seen_ms", seen->Clone());
    }
    const auto* forget_generation = device->FindString("forget_generation");
    const auto* contact = device->Find("last_seen_ms");
    if (forget_generation && ValidForgetGeneration(*forget_generation) &&
        (!contact || contact->is_none() || contact->GetIfDouble()) &&
        StaleCircleDevice(contact ? contact->GetIfDouble() : std::nullopt)) {
      install.Set("forget_generation", *forget_generation);
    }
    // A sync receipt is independent of contact and belongs to this exact
    // already-scoped device row; never synthesize it from last_seen_ms.
    if (const auto* synced = device->Find("last_synced_ms");
        synced && synced->GetIfDouble().value_or(0) > 0) {
      install.Set("last_synced_ms", synced->Clone());
    }
    installs.Append(std::move(install));
  }
  return installs;
}

base::ListValue ProjectCircleEngineRows(const base::ListValue& machines) {
  base::ListValue rows;
  for (const auto& row : machines) {
    const auto* machine = row.GetIfDict();
    const auto* name = machine ? machine->FindString("name") : nullptr;
    const auto self = machine ? machine->FindBool("is_self") : std::nullopt;
    if (!name || name->empty() || name->size() > 31 || !self ||
        !(base::IsAsciiLower(name->front()) ||
          base::IsAsciiDigit(name->front())) ||
        !std::ranges::all_of(*name, [](char c) {
          return base::IsAsciiLower(c) || base::IsAsciiDigit(c) || c == '-';
        })) {
      continue;
    }
    rows.Append(base::DictValue().Set("name", *name).Set("is_self", *self));
  }
  return rows;
}

std::optional<base::DictValue> ReadCircleFromWorkspaceMenu(
    const WorkspaceRoster& roster,
    scoped_refptr<WorkspaceWindowSession> session) {
  if (!IsWorkspaceRosterCurrent(roster)) {
    return std::nullopt;
  }
  std::optional<CustodySession> login;
  if (!session) {
    if (roster.login_scope.workspace != "default") {
      return std::nullopt;
    }
    auto custody = ReadCustody(roster.login_owner, roster.engine);
    if (!custody.has_value()) {
      return std::nullopt;
    }
    auto transport =
        credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
    if (VerifyCustodySession(*custody, *transport) != roster.login_scope) {
      return std::nullopt;
    }
    login.emplace(std::move(*custody));
  }

  constexpr struct {
    const char* path;
    const char* key;
    bool can_be_unavailable;
  } kLists[] = {
      {"/api/magician/v2/peers", "peers", true},
      {"/api/magician/v2/peers/invites", "invites", true},
      {"/api/magician/v2/remote-machines", "machines", false},
      {"/api/magician/v2/devices", "devices", false},
  };
  constexpr std::string_view kDevices = "devices";
  constexpr std::string_view kMachines = "machines";
  const Scope scope{
      session ? session->roster().login_scope.principal
              : roster.login_scope.principal,
      session ? session->workspace().id : roster.login_scope.workspace};
  base::DictValue snapshot;
  for (const auto& list : kLists) {
    if (!IsWorkspaceRosterCurrent(roster)) {
      return std::nullopt;
    }
    auto reply =
        session ? session->Request("GET", list.path, {})
                : Send(*login, "GET", roster.engine.Resolve(list.path), {});
    // A disabled or temporarily unavailable Peers service does not make the
    // separately verified device roster unavailable. Keep auth errors and
    // malformed responses fail-closed.
    if (list.can_be_unavailable && reply && reply->status == 503) {
      snapshot.Set(list.key, base::ListValue());
      snapshot.Set("peerListsUnavailable", true);
      continue;
    }
    auto body =
        reply && reply->status == 200
            ? base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC)
            : std::nullopt;
    if (!body) {
      return std::nullopt;
    }
    if (kDevices == list.key) {
      auto installs = ProjectCircleInstallRows(*body, scope);
      if (!installs) {
        return std::nullopt;
      }
      snapshot.Set(list.key, std::move(*installs));
      continue;
    }
    auto* rows = body->FindList(list.key);
    if (!rows) {
      return std::nullopt;
    }
    if (kMachines == list.key) {
      snapshot.Set(list.key, ProjectCircleEngineRows(*rows));
    } else {
      snapshot.Set(list.key, std::move(*rows));
    }
  }
  constexpr char kHandoffs[] = "/api/magician/v2/work/circle-handoffs";
  auto handoffs =
      session ? session->Request("GET", kHandoffs, {})
              : Send(*login, "GET", roster.engine.Resolve(kHandoffs), {});
  if (auto body =
          handoffs && handoffs->status == 200
              ? base::JSONReader::ReadDict(handoffs->body, base::JSON_PARSE_RFC)
              : std::nullopt) {
    if (auto* rows = body->FindList("handoffs")) {
      snapshot.Set("handoffs", std::move(*rows));
    }
  }
  if (!IsWorkspaceRosterCurrent(roster) || (session && !session->current())) {
    return std::nullopt;
  }
  // This is the same native scope checked against the device response.
  // A renderer's current identity does not establish where this roster came
  // from.
  snapshot.Set("scope", base::DictValue()
                            .Set("principal", scope.principal)
                            .Set("workspace", scope.workspace));
  return snapshot;
}

std::optional<CircleForgetTarget> ReadCircleForgetTarget(
    const WorkspaceRoster& roster,
    scoped_refptr<WorkspaceWindowSession> session,
    std::string_view device_id,
    std::string_view generation) {
  if (!ValidForgetGeneration(generation)) {
    return std::nullopt;
  }
  const auto snapshot = ReadCircleFromWorkspaceMenu(roster, std::move(session));
  const auto* rows = snapshot ? snapshot->FindList("devices") : nullptr;
  std::optional<CircleForgetTarget> target;
  if (!rows) {
    return target;
  }
  for (const auto& value : *rows) {
    const auto* row = value.GetIfDict();
    const auto* id = row ? row->FindString("device_id") : nullptr;
    if (!id || *id != device_id) {
      continue;
    }
    const auto* reported = row->FindString("forget_generation");
    const auto* label = row->FindString("label");
    if (target || !reported || *reported != generation || !label ||
        label->empty() || label->size() > 512 || !base::IsStringUTF8(*label)) {
      return std::nullopt;
    }
    target = CircleForgetTarget{*id, *reported, *label,
                                row->FindDouble("last_seen_ms")};
  }
  return target;
}

CircleForgetResult ForgetCircleDevice(
    const WorkspaceRoster& roster,
    scoped_refptr<WorkspaceWindowSession> session,
    const CircleForgetTarget& target,
    const CustodyLiveness& document_live,
    base::TimeTicks deadline) {
  constexpr char kPath[] =
      "/api/magician/v2/settings/browser-sync/forget-desktop";
  const auto current = [&] {
    return document_live.data.load() && base::TimeTicks::Now() < deadline &&
           IsWorkspaceRosterCurrent(roster) && (!session || session->current());
  };
  if (!current() || !StaleCircleDevice(target.last_seen_ms)) {
    return CircleForgetResult::kChanged;
  }
  auto body = base::WriteJsonWithOptions(
      base::DictValue()
          .Set("device_id", target.device_id)
          .Set("forget_generation", target.generation)
          .Set("label", target.label)
          .Set("last_seen_ms", target.last_seen_ms
                                   ? base::Value(*target.last_seen_ms)
                                   : base::Value()),
      base::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
  if (!body || body->size() > 4096) {
    return CircleForgetResult::kChanged;
  }
  std::optional<credential::InboundHttp> reply;
  if (session) {
    if (!current()) {
      return CircleForgetResult::kChanged;
    }
    reply = session->Request("POST", kPath, std::move(*body));
  } else {
    if (roster.login_scope.workspace != "default") {
      return CircleForgetResult::kChanged;
    }
    auto login = ReadCustody(roster.login_owner, roster.engine);
    auto transport =
        credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(3));
    if (!login || !transport ||
        VerifyCustodySession(*login, *transport) != roster.login_scope ||
        !current()) {
      return CircleForgetResult::kChanged;
    }
    reply =
        Send(*login, "POST", roster.engine.Resolve(kPath), std::move(*body));
  }
  if (!reply || !current()) {
    return CircleForgetResult::kUnconfirmed;
  }
  if (reply->status == 204) {
    return CircleForgetResult::kForgotten;
  }
  return reply->status == 409 ? CircleForgetResult::kChanged
                              : CircleForgetResult::kUnconfirmed;
}

std::optional<GURL> LaunchCircleWheel(
    const WorkspaceRoster& roster,
    scoped_refptr<WorkspaceWindowSession> session,
    std::string body) {
  constexpr char kLaunch[] = "/api/magician/v2/work/circle-handoffs/launch";
  constexpr char kViewer[] = "/api/magician/v2/auth/browser-signin/view";
  if (!IsWorkspaceRosterCurrent(roster)) {
    return std::nullopt;
  }
  std::optional<credential::InboundHttp> reply;
  if (session) {
    reply = session->Request("POST", kLaunch, std::move(body));
  } else {
    if (roster.login_scope.workspace != "default") {
      return std::nullopt;
    }
    auto custody = ReadCustody(roster.login_owner, roster.engine);
    auto transport =
        credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
    if (!custody ||
        VerifyCustodySession(*custody, *transport) != roster.login_scope) {
      return std::nullopt;
    }
    reply =
        Send(*custody, "POST", roster.engine.Resolve(kLaunch), std::move(body));
  }
  if (!reply || reply->status != 200 || !IsWorkspaceRosterCurrent(roster)) {
    return std::nullopt;
  }
  auto result = base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  std::ranges::fill(reply->body, '\0');
  auto* ticket = result ? result->FindString("ticket") : nullptr;
  const auto* viewer_path =
      result ? result->FindString("viewer_path") : nullptr;
  // This is the HTTP viewer. A response selecting a transport must go to
  // its native consumer and may never become an HTTP viewer navigation.
  if (!ticket || result->contains("transport") || !viewer_path ||
      *viewer_path != kViewer || ticket->size() != 68 ||
      !ticket->starts_with("bsi_") ||
      !std::ranges::all_of(std::string_view(*ticket).substr(4), [](char c) {
        return base::IsAsciiDigit(c) || (c >= 'a' && c <= 'f');
      })) {
    return std::nullopt;
  }
  GURL::Replacements parts;
  parts.SetRefStr(*ticket);
  auto viewer = roster.engine.Resolve(kViewer).ReplaceComponents(parts);
  std::ranges::fill(*ticket, '\0');
  return viewer;
}

namespace {

constexpr std::string_view kCircleHandoffInvite =
    "/api/magician/v2/work/circle-handoffs/invite";
constexpr std::string_view kCircleHandoffInvites =
    "/api/magician/v2/work/circle-handoffs/invites/";

std::optional<base::DictValue> CircleOwnerRequest(
    const WorkspaceRoster& roster,
    WorkspaceWindowSession* session,
    const CustodyLiveness& document_live,
    std::string_view method,
    std::string_view path,
    std::string body,
    size_t response_limit) {
  const auto current = [&] {
    return document_live.data.load() && IsWorkspaceRosterCurrent(roster) &&
           (!session || session->current());
  };
  if (!current()) {
    return std::nullopt;
  }
  std::optional<credential::InboundHttp> reply;
  if (session) {
    reply = session->Request(method, path, std::move(body));
  } else {
    if (roster.login_scope.workspace != "default") {
      return std::nullopt;
    }
    auto login = ReadCustody(roster.login_owner, roster.engine);
    auto transport =
        credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
    if (!login || !transport ||
        VerifyCustodySession(*login, *transport) != roster.login_scope ||
        !current()) {
      return std::nullopt;
    }
    reply = Send(*login, method, roster.engine.Resolve(path), std::move(body));
  }
  if (!reply || reply->status != 200 || reply->body.size() > response_limit ||
      !current()) {
    return std::nullopt;
  }
  return base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
}

bool CircleDisplayField(const std::string* field, size_t limit) {
  return field && !field->empty() && field->size() <= limit &&
         base::IsStringUTF8(*field) &&
         std::ranges::none_of(
             *field, [](unsigned char c) { return c < 32 || c == 127; });
}

}  // namespace

std::optional<base::ListValue> ReadCircleHandoffDesktops(
    const WorkspaceRoster& roster,
    WorkspaceWindowSession* session,
    const CustodyLiveness& document_live) {
  auto devices = CircleOwnerRequest(roster, session, document_live, "GET",
                                    "/api/magician/v2/devices", {}, 512 * 1024);
  const Scope scope{
      session ? session->roster().login_scope.principal
              : roster.login_scope.principal,
      session ? session->workspace().id : roster.login_scope.workspace};
  const auto* rows = devices ? devices->FindList("devices") : nullptr;
  const auto* principal = devices ? devices->FindString("principal") : nullptr;
  const auto* workspace = devices ? devices->FindString("workspace") : nullptr;
  if (!rows || !principal || *principal != scope.principal || !workspace ||
      *workspace != scope.workspace ||
      !devices->FindBool("pairing_available").value_or(false)) {
    return std::nullopt;
  }
  base::ListValue projection;
  base::flat_set<std::string> seen;
  for (const auto& value : *rows) {
    const auto* row = value.GetIfDict();
    if (!row) {
      return std::nullopt;
    }
    const auto* kind = row->FindString("client_kind");
    const auto* capabilities = row->FindList("capabilities");
    const auto* peer_key = row->Find("peer_key");
    const auto* revision = row->FindString("peer_key_revision");
    if (!kind || *kind != "desktop" || !capabilities ||
        !std::ranges::any_of(*capabilities,
                             [](const base::Value& capability) {
                               const auto* name = capability.GetIfString();
                               return name && *name == "edge_client";
                             }) ||
        !peer_key || peer_key->is_none() || !revision ||
        !base::Uuid::ParseLowercase(*revision).is_valid()) {
      continue;
    }
    const auto* row_principal = row->FindString("principal");
    const auto* row_workspace = row->FindString("workspace");
    const auto* id = row->FindString("device_id");
    const auto* label = row->FindString("label");
    if (!row_principal || *row_principal != scope.principal || !row_workspace ||
        *row_workspace != scope.workspace || !CircleDisplayField(id, 256) ||
        !CircleDisplayField(label, 640) || !seen.insert(*id).second ||
        projection.size() == 32) {
      return std::nullopt;
    }
    projection.Append(
        base::DictValue().Set("peer_device_id", *id).Set("label", *label));
  }
  return projection;
}

std::optional<CircleHandoffInvitation> SendCircleHandoffInvitation(
    const WorkspaceRoster& roster,
    WorkspaceWindowSession* session,
    const CustodyLiveness& document_live,
    const CircleHandoffTarget& target) {
  // The engine independently binds the exact current request, execution,
  // enrolled peer and pairing revision when it publishes the invitation.
  auto desktops = ReadCircleHandoffDesktops(roster, session, document_live);
  if (!desktops ||
      !std::ranges::any_of(*desktops, [&](const base::Value& desktop) {
        const auto* id = desktop.GetDict().FindString("peer_device_id");
        return id && *id == target.peer_device_id;
      })) {
    return std::nullopt;
  }
  auto body =
      base::WriteJson(base::DictValue()
                          .Set("request_id", target.request_id)
                          .Set("execution_id", target.execution_id)
                          .Set("peer_device_id", target.peer_device_id));
  if (!body || body->size() > 4096) {
    return std::nullopt;
  }
  // Starting the clock before dispatch can only shorten the UI's deadline.
  const auto started = base::TimeTicks::Now();
  auto result =
      CircleOwnerRequest(roster, session, document_live, "POST",
                         kCircleHandoffInvite, std::move(*body), 4096);
  const auto* id = result ? result->FindString("invite_id") : nullptr;
  const auto expiry = result ? result->FindInt("expires_in") : std::nullopt;
  if (!id || result->size() != 2 ||
      !base::Uuid::ParseLowercase(*id).is_valid() || !expiry || *expiry < 1 ||
      *expiry > 60) {
    return std::nullopt;
  }
  return CircleHandoffInvitation{*id, started + base::Seconds(*expiry)};
}

std::optional<std::string> ReadCircleHandoffInviteState(
    const WorkspaceRoster& roster,
    WorkspaceWindowSession* session,
    const CustodyLiveness& document_live,
    const CircleHandoffTarget& target,
    const CircleHandoffInvitation& invite) {
  const auto path = base::StrCat(
      {kCircleHandoffInvites, invite.id, "/status?request_id=",
       base::EscapeQueryParamValue(target.request_id, false), "&execution_id=",
       base::EscapeQueryParamValue(target.execution_id, false),
       "&peer_device_id=",
       base::EscapeQueryParamValue(target.peer_device_id, false)});
  auto result =
      CircleOwnerRequest(roster, session, document_live, "GET", path, {}, 4096);
  const auto* state = result ? result->FindString("state") : nullptr;
  if (!state || result->size() != 2 ||
      !result->FindBool("ok").value_or(false) ||
      (*state != "waiting" && *state != "declined" && *state != "expired" &&
       *state != "accepted")) {
    return std::nullopt;
  }
  return *state;
}

scoped_refptr<WorkspaceWindowSession> MintWorkspaceWindowSession(
    WorkspaceRoster roster,
    std::string_view workspace_id) {
  const auto row =
      std::ranges::find(roster.rows, workspace_id, &WorkspaceRow::id);
  if (row == roster.rows.end() || !IsWorkspaceRosterCurrent(roster)) {
    return nullptr;
  }
  auto login = ReadCustody(roster.login_owner, roster.engine);
  auto body = base::WriteJson(base::DictValue().Set("workspace", workspace_id));
  if (!login.has_value() || !body) {
    return nullptr;
  }
  auto reply = Send(*login, "POST", roster.engine.Resolve(kWindowSession),
                    std::move(*body));
  if (!reply || reply->status != 201) {
    return nullptr;
  }
  Scope scope;
  auto child = ParseCustodyLogin(roster.engine, reply->body, &scope);
  auto object = base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  std::ranges::fill(reply->body, '\0');
  if (auto* token = object ? object->FindString("token") : nullptr) {
    std::ranges::fill(*token, '\0');
  }
  const auto* sign_in_set =
      object ? object->FindString("sign_in_set") : nullptr;
  const auto color = object ? object->FindInt("color_rgb") : std::nullopt;
  const auto* generation = object ? object->FindString("generation") : nullptr;
  if (!child) {
    return nullptr;
  }
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(3));
  if (scope != Scope{roster.login_scope.principal, row->id} || !sign_in_set ||
      *sign_in_set != row->sign_in_set || !generation ||
      *generation != row->generation || !color ||
      *color != static_cast<int>(row->color_rgb) ||
      VerifyCustodySession(*child, *transport) != scope ||
      !IsWorkspaceRosterCurrent(roster)) {
    LogoutCustodySession(*child, *transport);
    return nullptr;
  }
  WorkspaceRow workspace = *row;
  return base::MakeRefCounted<WorkspaceWindowSession>(
      std::move(roster), std::move(workspace), std::move(*child));
}

base::UnguessableToken RegisterWorkspaceWindowSession(
    const base::FilePath& profile_path,
    scoped_refptr<WorkspaceWindowSession> credential) {
  const auto key = base::UnguessableToken::Create();
  WindowSessions().emplace(key,
                           WindowEntry{profile_path, std::move(credential)});
  return key;
}

void ForgetWorkspaceWindowSession(const base::UnguessableToken& key) {
  auto found = WindowSessions().find(key);
  if (found != WindowSessions().end()) {
    found->second.credential->RetireStartupQueueTransport();
    WindowSessions().erase(found);
  }
  GetStartupSession().ForgetWorkspaceQueue(key);
}

scoped_refptr<WorkspaceWindowSession> WorkspaceSessionForWindow(
    const BrowserWindowInterface& browser) {
  const auto* init = BrowserInitState::From(&browser);
  if (!init || !init->magican_workspace()) {
    return nullptr;
  }
  const auto it = WindowSessions().find(init->magican_workspace_session_key());
  if (it == WindowSessions().end() ||
      browser.GetProfile()->GetPath() != it->second.profile_path ||
      !it->second.credential->current()) {
    return nullptr;
  }
  const auto& session = it->second.credential;
  const auto& binding = *init->magican_workspace();
  if (binding.principal != session->roster().login_scope.principal ||
      binding.workspace_id != session->workspace().id ||
      binding.sign_in_set_id != session->workspace().sign_in_set ||
      binding.generation != session->workspace().generation) {
    return nullptr;
  }
  return session;
}

bool RequiresWorkspaceWindowSession(const BrowserWindowInterface& browser) {
  const auto* init = BrowserInitState::From(&browser);
  return init && init->RequiresMagicanWorkspaceSession();
}

void RegisterWorkspaceHostedView(content::WebContents& contents,
                                 BrowserWindowInterface& browser) {
  if (const auto* owner = HostedViewOwner::FromWebContents(&contents)) {
    if (owner->window() == &browser) {
      return;
    }
    UnregisterWorkspaceHostedView(contents);
  }
  HostedViewOwner::CreateForWebContents(&contents, browser);
}

void UnregisterWorkspaceHostedView(content::WebContents& contents) {
  if (auto* owner = HostedViewOwner::FromWebContents(&contents)) {
    owner->Retire();
    contents.RemoveUserData(HostedViewOwner::UserDataKey());
  }
}

base::CallbackListSubscription ObserveWorkspaceHostedViewRetirement(
    content::WebContents& contents,
    base::RepeatingClosure on_retired) {
  auto* owner = HostedViewOwner::FromWebContents(&contents);
  return owner ? owner->ObserveRetirement(std::move(on_retired))
               : base::CallbackListSubscription();
}

BrowserWindowInterface* WorkspaceHostedViewOwner(
    content::RenderFrameHost& frame) {
  const auto& url = frame.GetLastCommittedURL();
  if (!frame.IsActive() || frame.IsErrorDocument() || !frame.GetWebUI() ||
      !chrome::IsPackagedMagicanUiUrl(url) ||
      !frame.GetLastCommittedOrigin().IsSameOriginWith(url)) {
    return nullptr;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  if (!contents || contents->GetPrimaryMainFrame() != &frame ||
      frame.GetParentOrOuterDocument()) {
    return nullptr;
  }
  const auto* registration = HostedViewOwner::FromWebContents(contents);
  auto* browser = registration ? registration->window() : nullptr;
  return browser && !browser->IsDeleteScheduled() &&
                 browser->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
                 browser->GetProfile() == contents->GetBrowserContext()
             ? browser
             : nullptr;
}

std::optional<WindowScopeAuthority> LiveWindowScope(
    const BrowserWindowInterface& browser) {
  if (RequiresWorkspaceWindowSession(browser)) {
    auto session = WorkspaceSessionForWindow(browser);
    if (!session) {
      return std::nullopt;
    }
    return WindowScopeAuthority{
        .scope = Scope{session->roster().login_scope.principal,
                       session->workspace().id},
        .grant = {},
        .workspace_session = std::move(session)};
  }
  const auto key = reinterpret_cast<uintptr_t>(browser.GetProfile());
  auto grant = GetStartupSession().SessionAuthority(key);
  auto scope = GetStartupSession().VerifiedScope(key);
  if (!grant || !scope) {
    return std::nullopt;
  }
  return WindowScopeAuthority{.scope = std::move(*scope),
                              .grant = std::move(*grant),
                              .workspace_session = nullptr};
}

base::expected<WorkspaceRoster, WorkspaceRestoreReadError>
ReadWorkspaceRosterForRestore(CustodyOwner login_owner,
                              CustodyTicket ticket,
                              std::optional<uint64_t> route_revision) {
  auto route = edge::ReadSelectedSettingsEngineRoute();
  if (!ticket.current() || !route ||
      (route_revision && route->revision != *route_revision) ||
      !url::Origin::Create(route->url)
           .IsSameOriginWith(GURL(chrome::kMagicianEngineOrigin))) {
    return base::unexpected(WorkspaceRestoreReadError::kRefused);
  }
  auto login = ReadCustody(login_owner, route->url);
  if (!login.has_value()) {
    return base::unexpected(WorkspaceRestoreReadError::kRefused);
  }
  auto reply = Send(*login, "GET", route->url.Resolve(kAuthSession), {});
  if (!ticket.current()) {
    return base::unexpected(WorkspaceRestoreReadError::kRefused);
  }
  if (!reply || reply->status == 503) {
    return base::unexpected(WorkspaceRestoreReadError::kEngineUnreachable);
  }
  if (reply->status != 200) {
    return base::unexpected(WorkspaceRestoreReadError::kRefused);
  }
  auto object = base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  const auto* principal = object ? object->FindString("principal") : nullptr;
  const auto* workspace = object ? object->FindString("workspace") : nullptr;
  const auto* rows = object ? object->FindList("workspaces") : nullptr;
  if (!principal || !IsSlug(*principal) || !workspace || !IsSlug(*workspace) ||
      !rows || rows->empty() || rows->size() > kRosterLimit) {
    return base::unexpected(WorkspaceRestoreReadError::kRefused);
  }
  WorkspaceRoster roster{std::move(login_owner),
                         std::move(ticket),
                         route->url,
                         route->revision,
                         Scope{*principal, *workspace},
                         {},
                         login->expiry()};
  for (const auto& entry : *rows) {
    const auto* dictionary = entry.GetIfDict();
    auto row = dictionary ? ReadRow(*dictionary) : std::nullopt;
    if (!row ||
        dictionary->FindInt("display_order") !=
            static_cast<int>(roster.rows.size()) ||
        std::ranges::contains(roster.rows, row->id, &WorkspaceRow::id)) {
      return base::unexpected(WorkspaceRestoreReadError::kRefused);
    }
    roster.rows.push_back(std::move(*row));
  }
  if (roster.rows.front().id != "default" ||
      roster.rows.front().sign_in_set != "personal" ||
      !std::ranges::contains(roster.rows, *workspace, &WorkspaceRow::id) ||
      !IsWorkspaceRosterCurrent(roster)) {
    return base::unexpected(WorkspaceRestoreReadError::kRefused);
  }
  return roster;
}

}  // namespace magican::startup
