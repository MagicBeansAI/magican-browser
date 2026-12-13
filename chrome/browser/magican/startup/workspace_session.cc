// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/workspace_session.h"

#include <algorithm>
#include <map>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/browser_thread.h"
#include "url/origin.h"

namespace magican::startup {
namespace {

constexpr char kAuthSession[] = "/api/magician/v2/auth/session";
constexpr char kWindowSession[] =
    "/api/magician/v2/auth/session/workspace-window";
constexpr size_t kRosterLimit = 512;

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

std::optional<WorkspaceRow> ReadRow(const base::DictValue& row) {
  const auto* id = row.FindString("id");
  const auto* label = row.FindString("display_name");
  const auto* sign_in_set = row.FindString("sign_in_set");
  const auto color = row.FindInt("color_rgb");
  const auto* generation = row.FindString("generation");
  if (!generation || generation->empty() || generation->size() > 64 || !id ||
      !IsSlug(*id) || !label || label->empty() || label->size() > 512 ||
      !sign_in_set || !IsSlug(*sign_in_set) || !color || *color < 0 ||
      *color > 0xffffff) {
    return std::nullopt;
  }
  return WorkspaceRow{*id, *label, *sign_in_set, static_cast<uint32_t>(*color),
                      *generation};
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
  static base::NoDestructor<
      base::RepeatingCallbackList<void(const base::FilePath&, std::string_view)>>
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

bool WorkspaceSignInConfirmationMatchesRows(const WorkspaceRoster& roster,
                                            std::string_view workspace_id,
                                            std::string_view share_with,
                                            std::string_view body) {
  const auto source = std::ranges::find(roster.rows, workspace_id,
                                        &WorkspaceRow::id);
  const auto target = std::ranges::find(roster.rows, share_with,
                                        &WorkspaceRow::id);
  auto confirmation = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  const auto* source_generation =
      confirmation ? confirmation->FindString("expected_source_generation")
                   : nullptr;
  const auto* source_set =
      confirmation ? confirmation->FindString("expected_source_set") : nullptr;
  const auto* destination_generation =
      confirmation ? confirmation->FindString("expected_destination_generation")
                   : nullptr;
  const auto* destination_set =
      confirmation ? confirmation->FindString("expected_destination_set")
                   : nullptr;
  const bool confirmed =
      confirmation && confirmation->FindBool("confirm_retire_own_set") == true;
  return source != roster.rows.end() && target != roster.rows.end() &&
         source != target && confirmed && source_generation && source_set &&
         destination_generation && destination_set &&
         source->generation == *source_generation &&
         source->sign_in_set == *source_set &&
         target->generation == *destination_generation &&
         target->sign_in_set == *destination_set;
}

WorkspaceSignInMigration ShareWorkspaceSignIns(
    const WorkspaceRoster& roster,
    std::string_view workspace_id,
    std::string_view share_with,
    std::string body) {
  if (!IsWorkspaceRosterCurrent(roster)) {
    return {};
  }
  if (!WorkspaceSignInConfirmationMatchesRows(roster, workspace_id, share_with,
                                              body)) {
    const auto source = std::ranges::find(roster.rows, workspace_id,
                                          &WorkspaceRow::id);
    const auto target = std::ranges::find(roster.rows, share_with,
                                          &WorkspaceRow::id);
    auto confirmation = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
    const auto* previous = confirmation
                               ? confirmation->FindString("expected_source_set")
                               : nullptr;
    if (source == roster.rows.end() || target == roster.rows.end() || !previous) {
      return {};
    }
    const auto migrations = ReadWorkspaceSignInMigrations(roster);
    const auto migration = std::ranges::find_if(
        migrations, [&](const WorkspaceSignInMigration& candidate) {
          return candidate.workspace == source->id &&
                 candidate.share_with == target->id &&
                 candidate.previous_set == *previous &&
                 candidate.current_set == target->sign_in_set;
        });
    return migration == migrations.end()
               ? WorkspaceSignInMigration{}
               : *migration;
  }
  const auto source = std::ranges::find(roster.rows, workspace_id,
                                        &WorkspaceRow::id);
  const auto target = std::ranges::find(roster.rows, share_with,
                                        &WorkspaceRow::id);
  auto login = ReadCustody(roster.login_owner, roster.engine);
  if (!login.has_value()) {
    return {};
  }
  auto transport = credential::CreateDirectLoopbackUrlSessionTransport(
      base::Seconds(5));
  if (VerifyCustodySession(*login, *transport) != roster.login_scope) {
    return {};
  }
  auto reply = Send(*login, "POST",
                    roster.engine.Resolve(base::StrCat(
                        {"/api/magician/v2/workspaces/", workspace_id,
                         "/sign-in-set"})),
                    std::move(body));
  if (!reply || reply->status != 200 || !IsWorkspaceRosterCurrent(roster)) {
    return WorkspaceSignInMigration{reply ? reply->status : 0, "", "", "", "", "", ""};
  }
  auto object = base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  auto migration = object ? object->FindDict("migration") : nullptr;
  const auto* workspace = migration ? migration->FindString("workspace") : nullptr;
  const auto* generation =
      migration ? migration->FindString("workspace_generation") : nullptr;
  const auto* previous = migration ? migration->FindString("previous_set") : nullptr;
  const auto* current = migration ? migration->FindString("current_set") : nullptr;
  const auto* share = migration ? migration->FindString("share_with") : nullptr;
  const auto* purge = migration ? migration->FindString("purge_after") : nullptr;
  if (!workspace || *workspace != source->id || !generation ||
      *generation != source->generation || !previous ||
      *previous != source->sign_in_set || !current ||
      *current != target->sign_in_set || !share || *share != target->id ||
      !purge || purge->empty()) {
    return WorkspaceSignInMigration{reply->status, "", "", "", "", "", ""};
  }
  return WorkspaceSignInMigration{reply->status, *workspace, *share, *generation,
                                  *previous, *current, *purge};
}

std::vector<WorkspaceSignInMigration> ReadWorkspaceSignInMigrations(
    const WorkspaceRoster& roster) {
  if (!IsWorkspaceRosterCurrent(roster)) {
    return {};
  }
  auto login = ReadCustody(roster.login_owner, roster.engine);
  if (!login.has_value()) {
    return {};
  }
  auto transport = credential::CreateDirectLoopbackUrlSessionTransport(
      base::Seconds(5));
  if (VerifyCustodySession(*login, *transport) != roster.login_scope) {
    return {};
  }
  auto reply = Send(*login, "GET",
                    roster.engine.Resolve("/workspaces/sign-in-migrations"),
                    {});
  auto rows = reply && reply->status == 200
                  ? base::JSONReader::Read(reply->body, base::JSON_PARSE_RFC)
                  : std::nullopt;
  if (!rows || !rows->is_list()) {
    return {};
  }
  std::vector<WorkspaceSignInMigration> migrations;
  for (const auto& row : rows->GetList()) {
    const auto* migration = row.GetIfDict();
    const auto* workspace = migration ? migration->FindString("workspace") : nullptr;
    const auto* generation =
        migration ? migration->FindString("workspace_generation") : nullptr;
    const auto* previous = migration ? migration->FindString("previous_set") : nullptr;
    const auto* current = migration ? migration->FindString("current_set") : nullptr;
    const auto* share = migration ? migration->FindString("share_with") : nullptr;
    const auto* purge = migration ? migration->FindString("purge_after") : nullptr;
    if (workspace && generation && previous && current && share && purge) {
      migrations.push_back(WorkspaceSignInMigration{
          200, *workspace, *share, *generation, *previous, *current, *purge});
    }
  }
  return migrations;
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

bool WorkspaceWindowSession::current() const {
  return IsWorkspaceRosterEpochCurrent(roster_) &&
         session_.expiry() > base::Time::Now();
}

std::optional<credential::InboundHttp> WorkspaceWindowSession::Request(
    std::string_view method,
    std::string_view path,
    std::string body) const {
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
  auto reply = Send(session_, method, target, std::move(body));
  return current() && IsWorkspaceRosterCurrent(roster_) ? std::move(reply)
                                                        : std::nullopt;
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
  } kLists[] = {
      {"/api/magician/v2/peers", "peers"},
      {"/api/magician/v2/peers/invites", "invites"},
      {"/api/magician/v2/remote-machines", "machines"},
      {"/api/magician/v2/devices", "devices"},
  };
  base::DictValue snapshot;
  for (const auto& list : kLists) {
    if (!IsWorkspaceRosterCurrent(roster)) {
      return std::nullopt;
    }
    auto reply = session ? session->Request("GET", list.path, {})
                         : Send(*login, "GET", roster.engine.Resolve(list.path),
                                {});
    auto body = reply && reply->status == 200
                    ? base::JSONReader::ReadDict(reply->body,
                                                 base::JSON_PARSE_RFC)
                    : std::nullopt;
    auto* rows = body ? body->FindList(list.key) : nullptr;
    if (!rows) {
      return std::nullopt;
    }
    snapshot.Set(list.key, std::move(*rows));
  }
  if (!IsWorkspaceRosterCurrent(roster) || (session && !session->current())) {
    return std::nullopt;
  }
  return snapshot;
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
  WindowSessions().erase(key);
}

scoped_refptr<WorkspaceWindowSession> WorkspaceSessionForWindow(
    const BrowserWindowInterface& browser) {
  const auto* init = BrowserInitState::From(&browser);
  if (!init || !init->magican_workspace()) {
    return nullptr;
  }
  const auto it = WindowSessions().find(
      init->magican_workspace_session_key());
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
