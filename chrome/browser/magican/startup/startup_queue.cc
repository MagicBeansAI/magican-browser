// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <algorithm>
#include <limits>
#include <utility>

#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/startup/startup_custody.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/common/magican_feed_first_url.h"
#include "crypto/random.h"
#include "crypto/secure_util.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::startup {
namespace {

constexpr size_t kMaxRequestChars = 4096;
constexpr char kStartupStatus[] = "/api/magician/v2/startup";
constexpr char kWorkspaceDocument[] =
    "/api/magician/v2/startup/workspace/document";
constexpr char kWorkspaceAccept[] = "/api/magician/v2/startup/workspace/accept";
constexpr char kWorkspaceReceipt[] =
    "/api/magician/v2/startup/workspace/receipt";
constexpr char kWorkspaceRetire[] = "/api/magician/v2/startup/workspace/retire";
constexpr char kWorkspaceCancel[] = "/api/magician/v2/startup/workspace/cancel";

bool WorkspaceEngineKind(std::string_view kind) {
  return kind == "do" || kind == "teach" || kind == "drop";
}

std::optional<base::DictValue> QueueResponse(
    const std::optional<credential::InboundHttp>& response) {
  if (!response || response->body.size() > 8192) {
    return std::nullopt;
  }
  return base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
}

bool FieldEquals(const base::DictValue& body,
                 std::string_view field,
                 std::string_view value) {
  const auto* field_value = body.FindString(field);
  return field_value && *field_value == value;
}

std::optional<std::string> ReadWorkspaceQueueBoot(
    const WorkspaceQueueTransport& transport,
    const base::RepeatingCallback<bool()>& document_current) {
  if (!transport || !document_current.Run()) {
    return std::nullopt;
  }
  const auto status =
      transport.Run("GET", kStartupStatus, {}, document_current);
  const auto startup = QueueResponse(status);
  const auto* boot = startup ? startup->FindString("bootId") : nullptr;
  const auto* protocol = startup ? startup->FindDict("protocol") : nullptr;
  if (!status || status->status != 200 || !boot || boot->empty() ||
      boot->size() > 512 || !protocol || protocol->FindInt("min") != 1 ||
      protocol->FindInt("max").value_or(0) < 1) {
    return std::nullopt;
  }
  return *boot;
}

std::string NavigationBody(int64_t navigation) {
  return base::WriteJson(base::DictValue().Set(
                             "navigationId", base::NumberToString(navigation)))
      .value_or("");
}

bool KnownKind(std::string_view kind) {
  return kind == "do" || kind == "teach" || kind == "drop" || kind == "dev" ||
         kind == "connect";
}

bool ValidDevProjectId(std::string_view id) {
  return !id.empty() && id.size() <= 256 && id != "." && id != ".." &&
         base::ContainsOnlyChars(id,
                                 "abcdefghijklmnopqrstuvwxyz"
                                 "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-");
}

bool SameBytes(std::string_view left, std::string_view right) {
  return left.size() == right.size() &&
         crypto::SecureMemEqual(base::as_byte_span(left),
                                base::as_byte_span(right));
}

void SetJsonInt(base::DictValue& body, const char* name, uint64_t value) {
  if (value <= static_cast<uint64_t>(std::numeric_limits<int>::max())) {
    body.Set(name, static_cast<int>(value));
  } else {
    body.Set(name, static_cast<double>(value));
  }
}

base::DictValue QueueSummary(const StartupQueueRow& row) {
  base::DictValue item;
  item.Set("id", row.id);
  item.Set("kind", row.kind);
  item.Set("stage", row.stage);
  SetJsonInt(item, "sequence", row.sequence);
  if (row.scope) {
    item.Set("scope", base::DictValue()
                          .Set("principal", row.scope->principal)
                          .Set("workspace", row.scope->workspace));
  } else {
    item.Set("scope", base::Value());
  }
  return item;
}

std::string PageClaimJson(const StartupQueueRow& row, bool with_work) {
  base::DictValue root;
  root.Set("lease", row.lease);
  root.Set("requestId", row.id);
  root.Set("kind", row.kind);
  if (!row.dev_project_id.empty()) {
    root.Set("devProjectId", row.dev_project_id);
  }
  if (!with_work) {
    root.Set("work", base::Value());
  } else {
    root.Set("work",
             base::DictValue().Set("text", row.text).Set("source", row.source));
  }
  return base::WriteJson(root).value_or(std::string());
}

bool SameScope(const std::optional<Scope>& left, const Scope& right) {
  return left && *left == right;
}

bool WorkspaceQueueDocumentOk(const StartupDocument& document) {
  if (!document.workspace_window_key ||
      document.workspace_window_key->is_empty() || !document.workspace_scope ||
      document.profile_key == 0 || !document.primary_main_frame) {
    return false;
  }
  StartupDocument feed_document = document;
  feed_document.off_the_record = false;
  if (document.path == "/composer") {
    return IsStartupSurface(feed_document, /*allow_dev=*/false);
  }
  return IsFeedFirstDocument(feed_document, /*allow_dev=*/false);
}

}  // namespace

std::optional<WorkspaceQueueChild> WorkspaceQueueChildPin::Read() const {
  const base::AutoLock guard(lock_);
  return child_;
}

void WorkspaceQueueChildPin::Store(std::optional<WorkspaceQueueChild> child) {
  const base::AutoLock guard(lock_);
  child_ = std::move(child);
}

WorkspaceQueueChild WorkspaceQueueChildPin::SetIfEmpty(
    WorkspaceQueueChild child) {
  const base::AutoLock guard(lock_);
  if (!child_) {
    child_ = std::move(child);
  }
  return *child_;
}

std::optional<WorkspaceQueueChild> WorkspaceQueueChildPin::ReplaceIf(
    const WorkspaceQueueChild& expected,
    WorkspaceQueueChild child) {
  const base::AutoLock guard(lock_);
  if (!child_ || child_->boot != expected.boot ||
      child_->transport != expected.transport) {
    return std::nullopt;
  }
  child_ = std::move(child);
  return child_;
}

std::optional<credential::InboundHttp> SendWorkspaceQueueHttp(
    const CustodySession& child,
    const Scope& scope,
    std::string_view method,
    std::string_view path,
    std::string body,
    base::RepeatingCallback<bool()> admit) {
  const GURL target = child.engine().Resolve(path);
  const bool lookup =
      method == "GET" && body.empty() &&
      (path == kStartupStatus ||
       (target.path() == kWorkspaceReceipt && target.has_query()));
  const bool write = method == "POST" && !body.empty() &&
                     (path == kWorkspaceDocument || path == kWorkspaceAccept ||
                      path == kWorkspaceRetire || path == kWorkspaceCancel);
  if ((!lookup && !write) || child.expiry() <= base::Time::Now() ||
      !chrome::IsDevLoopbackMagicanUrl(child.engine()) ||
      !url::Origin::Create(child.engine()).IsSameOriginWith(target) ||
      target.PathForRequestPiece() != path || path.size() > 2048 ||
      body.size() > 32768 || (admit && !admit.Run())) {
    return std::nullopt;
  }
  credential::OutboundHttp request;
  request.method = std::string(method);
  request.url = target.spec();
  request.headers = {
      {"authorization", base::StrCat({"Bearer ", child.bearer()})},
      {"x-principal", scope.principal},
      {"x-workspace", scope.workspace}};
  if (write) {
    request.headers.emplace_back("content-type", "application/json");
    request.body = std::move(body);
    request.has_body = true;
  }
  request.admit = std::move(admit);
  auto transport = credential::CreateDirectLoopbackFetchTransport();
  auto response = transport->Send(request);
  std::ranges::fill(request.headers.front().second, '\0');
  return response ? std::make_optional(std::move(*response)) : std::nullopt;
}

bool RetireWorkspaceQueueNavigation(const WorkspaceQueueTransport& transport,
                                    int64_t navigation) {
  const auto response =
      transport.Run("POST", kWorkspaceRetire, NavigationBody(navigation), {});
  const auto body = QueueResponse(response);
  return response && response->status == 200 && body &&
         body->FindBool("retired") == true;
}

bool CancelWorkspaceQueueRequest(const WorkspaceQueueTransport& transport,
                                 std::string request_id) {
  const auto payload = base::WriteJson(
      base::DictValue().Set("requestId", std::move(request_id)));
  if (!payload) {
    return false;
  }
  const auto response = transport.Run("POST", kWorkspaceCancel, *payload, {});
  const auto body = QueueResponse(response);
  return response && response->status == 200 && body &&
         body->FindBool("cancelled") == true;
}

WorkspaceQueueResult RunWorkspaceQueueClaim(
    WorkspaceQueueAccess access,
    base::RepeatingCallback<bool()> document_current,
    WorkspaceQueueClaim claim) {
  const bool connect = claim.kind == "connect";
  if (!document_current.Run()) {
    return {.stage = connect ? "queued" : "checking"};
  }
  if (!claim.child || !claim.latest_child ||
      (!claim.checking && claim.document_json.empty())) {
    return {.stage = "conflict"};
  }
  auto pinned = claim.child->Read();
  // The receipt namespace belongs to the child that issued the note.
  // The HTTP lookup still sends the engine's current boot after a restart.
  const auto boot = ReadWorkspaceQueueBoot(
      pinned ? pinned->transport : access.probe, document_current);
  if (!boot) {
    return {.stage = claim.checking ? "checking" : "queued"};
  }
  // Connect runs only from an explicit page claim, and the queue refuses a
  // second claim once it has handed its proof to the page. A lost note reply
  // cannot have started provider work. Refresh only that unissued note.
  const bool refresh_connect_note = connect && pinned && pinned->boot != *boot;
  if (!pinned || refresh_connect_note) {
    if (claim.checking) {
      return {.stage = claim.source_navigation == claim.current_navigation
                           ? "queued"
                           : "needs-source"};
    }
    auto latest = claim.latest_child->Read();
    if (!latest || latest->boot != *boot) {
      auto fresh = access.mint ? access.mint.Run(document_current)
                               : WorkspaceQueueTransport();
      if (ReadWorkspaceQueueBoot(fresh, document_current) != boot) {
        return {.stage = "queued"};
      }
      latest = WorkspaceQueueChild{*boot, std::move(fresh)};
      claim.latest_child->Store(latest);
    }
    if (!document_current.Run()) {
      return {.stage = "queued"};
    }
    if (refresh_connect_note) {
      pinned = claim.child->ReplaceIf(*pinned, *latest);
    } else {
      pinned = claim.child->SetIfEmpty(*latest);
    }
    if (!pinned) {
      return {.stage = "queued"};
    }
  }
  const bool boot_changed = pinned->boot != *boot;
  if (connect && boot_changed) {
    return {.stage = "queued"};
  }
  const bool checking = claim.checking || boot_changed;
  const auto request = [&](std::string_view method, std::string_view path,
                           std::string body) {
    return pinned->transport.Run(method, path, std::move(body),
                                 document_current);
  };

  std::optional<credential::InboundHttp> response;
  if (checking) {
    const bool same_source =
        claim.source_navigation == claim.current_navigation;
    const bool retired = same_source || boot_changed ||
                         (document_current.Run() &&
                          RetireWorkspaceQueueNavigation(
                              pinned->transport, claim.source_navigation));
    const auto path = base::StrCat(
        {kWorkspaceReceipt,
         "?boot_id=", base::EscapeQueryParamValue(*boot, false),
         "&protocol=1&request_id=", claim.request_id, "&kind=", claim.kind});
    response = request("GET", path, {});
    const auto body = QueueResponse(response);
    if (response && response->status == 404 && body &&
        FieldEquals(*body, "error", "not_found") && retired) {
      return {.stage = same_source ? "queued" : "needs-source",
              .release_child = boot_changed};
    }
  } else {
    const auto noted =
        request("POST", kWorkspaceDocument, std::move(claim.document_json));
    const auto body = QueueResponse(noted);
    if (!noted || noted->status != 200 || !body ||
        body->FindBool("noted") != true) {
      if (noted && noted->status == 409 && body) {
        if (FieldEquals(*body, "error", "source_changed")) {
          const auto current_boot =
              ReadWorkspaceQueueBoot(pinned->transport, document_current);
          if (current_boot != boot) {
            return {.stage = connect ? "queued" : "checking"};
          }
          return {.stage = "needs-source"};
        }
        if (FieldEquals(*body, "error", "conflict")) {
          return {.stage = "conflict"};
        }
      }
      return {.stage = "queued"};
    }
    if (connect) {
      return {.stage = "noted"};
    }
    const auto accept = base::WriteJson(
        base::DictValue()
            .Set("bootId", *boot)
            .Set("protocol", 1)
            .Set("requestId", claim.request_id)
            .Set("kind", claim.kind)
            .Set("text", claim.intent)
            .Set("source", claim.source)
            .Set("navigationId", base::NumberToString(claim.source_navigation))
            .Set("approvalProof", claim.lease));
    if (!accept) {
      return {.stage = "conflict"};
    }
    response = request("POST", kWorkspaceAccept, *accept);
  }
  const auto body = QueueResponse(response);
  const auto* scope = body ? body->FindDict("scope") : nullptr;
  if (!scope || !FieldEquals(*scope, "principal", claim.scope.principal) ||
      !FieldEquals(*scope, "workspace", claim.scope.workspace) ||
      !FieldEquals(*body, "bootId", *boot) || body->FindInt("protocol") != 1 ||
      !FieldEquals(*body, "requestId", claim.request_id) ||
      !FieldEquals(*body, "kind", claim.kind)) {
    return {};
  }
  const auto* receipt = body->FindString("receiptId");
  if (response->status == 200 && FieldEquals(*body, "state", "accepted") &&
      receipt && !receipt->empty() && receipt->size() <= 512) {
    return {.stage = "accepted", .receipt_id = *receipt};
  }
  // This engine contract withholds an unknown owner outcome as 503.
  // An outbox response therefore permits an exact retry in the same document.
  if (checking && !boot_changed &&
      claim.source_navigation == claim.current_navigation &&
      response->status == 200 && FieldEquals(*body, "state", "outbox")) {
    return {.stage = "queued"};
  }
  if (response->status == 409 && FieldEquals(*body, "state", "conflict")) {
    return {.stage = "conflict"};
  }
  return {};
}

std::string StartupSession::OpaqueToken(std::string_view prefix) const {
  std::string token;
  do {
    token = base::StrCat(
        {prefix, base::HexEncodeLower(crypto::RandBytesAsArray<16>())});
  } while (token.find(process_nonce_hex_) != std::string::npos);
  return token;
}

bool StartupSession::QueueDocumentOk(const StartupDocument& document,
                                     bool allow_dev) const {
  return IsFeedFirstDocument(document, allow_dev);
}

StartupQueueRow* StartupSession::FindQueueRow(Profile* profile,
                                              std::string_view id) {
  if (!profile || id.empty()) {
    return nullptr;
  }
  for (StartupQueueRow& row : profile->queue) {
    if (row.id == id) {
      return &row;
    }
  }
  return nullptr;
}

std::string StartupSession::ReadStartupQueue(const StartupDocument& document,
                                             bool allow_dev) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  base::ListValue rows;
  if (document.workspace_window_key) {
    if (!WorkspaceQueueDocumentOk(document)) {
      return base::WriteJson(rows).value_or("[]");
    }
    const auto found = workspace_queues_.find(*document.workspace_window_key);
    if (found == workspace_queues_.end() ||
        found->second.scope != *document.workspace_scope) {
      return base::WriteJson(rows).value_or("[]");
    }
    for (const StartupQueueRow& row : found->second.rows) {
      if (!SameBytes(row.authority, found->second.authority) || !row.scope ||
          *row.scope != found->second.scope) {
        continue;
      }
      const bool draft_here = row.stage == "draft" &&
                              row.created_navigation == document.navigation_id;
      const bool bound_here =
          row.navigation_id && *row.navigation_id == document.navigation_id;
      const bool awaiting_feed = row.from_floor && row.stage == "queued" &&
                                 row.navigation_id == row.created_navigation;
      const bool needs_source = row.stage == "needs-source" && row.scope &&
                                *row.scope == found->second.scope;
      const bool checking = row.stage == "checking" && row.scope &&
                            *row.scope == found->second.scope;
      if (awaiting_feed || draft_here || bound_here || needs_source ||
          checking) {
        rows.Append(QueueSummary(row));
      }
    }
    return base::WriteJson(rows).value_or("[]");
  }
  Profile* profile = Find(document.profile_key);
  if (!profile || !QueueDocumentOk(document, allow_dev)) {
    return base::WriteJson(rows).value_or("[]");
  }
  for (const StartupQueueRow& row : profile->queue) {
    if (row.from_floor) {
      const auto scope = VerifiedScope(document.profile_key);
      if (!scope || !SameScope(row.scope, *scope) ||
          !SameBytes(row.authority, profile->display_handle) ||
          !IsFeedFirstDocument(document, /*allow_dev=*/false)) {
        continue;
      }
    }
    const bool draft_here = row.stage == "draft" &&
                            row.created_navigation == document.navigation_id;
    const bool bound_here =
        row.navigation_id && *row.navigation_id == document.navigation_id;
    const bool needs_source =
        row.stage == "needs-source" &&
        (row.kind != "dev" ||
         (profile->scope && SameScope(row.scope, *profile->scope)));
    const bool dev_check = row.kind == "dev" && row.stage == "checking" &&
                           profile->scope &&
                           SameScope(row.scope, *profile->scope) &&
                           SameBytes(row.authority, profile->display_handle) &&
                           IsFeedFirstDocument(document, /*allow_dev=*/false);
    const bool awaiting_feed = row.from_floor && row.stage == "queued" &&
                               row.navigation_id == row.created_navigation;
    if (!awaiting_feed && !draft_here && !bound_here && !needs_source &&
        !dev_check) {
      continue;
    }
    rows.Append(QueueSummary(row));
  }
  return base::WriteJson(rows).value_or("[]");
}

std::string StartupSession::ReadStartupFloorDevQueue(uintptr_t profile_key,
                                                     const Scope& scope) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  base::ListValue rows;
  const Profile* profile = Find(profile_key);
  if (!profile || !SameScope(VerifiedScope(profile_key), scope)) {
    return "[]";
  }
  for (const StartupQueueRow& row : profile->queue) {
    if (row.from_floor && SameScope(row.scope, scope) &&
        SameBytes(row.authority, profile->display_handle)) {
      rows.Append(QueueSummary(row));
    }
  }
  return base::WriteJson(rows).value_or("[]");
}

std::string StartupSession::ReadWorkspaceStartupFloorDevQueue(
    const base::UnguessableToken& workspace_key,
    const Scope& scope) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  base::ListValue rows;
  const auto found = workspace_queues_.find(workspace_key);
  if (found == workspace_queues_.end() || found->second.scope != scope) {
    return "[]";
  }
  for (const StartupQueueRow& row : found->second.rows) {
    if (row.from_floor && SameScope(row.scope, scope) &&
        SameBytes(row.authority, found->second.authority)) {
      rows.Append(QueueSummary(row));
    }
  }
  return base::WriteJson(rows).value_or("[]");
}

void StartupSession::ForgetWorkspaceQueue(
    const base::UnguessableToken& workspace_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto found = workspace_queues_.find(workspace_key);
  if (found == workspace_queues_.end()) {
    return;
  }
  for (StartupQueueRow& row : found->second.rows) {
    std::ranges::fill(row.text, '\0');
    row.text.clear();
    row.dev_project_id.clear();
    row.source.clear();
    row.lease.clear();
    row.page_json.clear();
    row.approval_proof.clear();
  }
  workspace_queues_.erase(found);
}

bool StartupSession::EnqueueStartupRequest(const StartupDocument& document,
                                           bool allow_dev,
                                           std::string_view kind,
                                           std::string_view text,
                                           std::string_view authority,
                                           std::optional<Scope> scope,
                                           std::string_view dev_project_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (document.workspace_window_key) {
    return EnqueueWorkspaceStartupRequest(document, kind, text,
                                          std::move(scope), dev_project_id);
  }
  Profile* profile = Find(document.profile_key);
  if (!profile || !QueueDocumentOk(document, allow_dev) || !KnownKind(kind) ||
      text.empty() || text.size() > kMaxRequestChars || authority.empty() ||
      authority.size() > 256 ||
      !SameBytes(authority, profile->display_handle)) {
    return false;
  }
  if (scope && (!IsValidScope(*scope) ||
                (profile->scope && *profile->scope != *scope))) {
    return false;
  }
  // A saved connection claim belongs to this signed-in packaged Feed
  // document. It cannot be a draft awaiting a later source or scope.
  if (kind == "connect" &&
      (!scope || !SameScope(VerifiedScope(document.profile_key), *scope) ||
       document.navigation_id <= 0 ||
       !IsFeedFirstDocument(document, /*allow_dev=*/false))) {
    return false;
  }
  // Dev requests already name one project in one signed-in workspace.
  // The generic draft path cannot create an unassigned Dev request.
  if (kind == "dev") {
    if (!scope || !SameScope(profile->scope, *scope) ||
        document.navigation_id <= 0 ||
        !IsFeedFirstDocument(document, /*allow_dev=*/false) ||
        !ValidDevProjectId(dev_project_id)) {
      return false;
    }
  } else if (!dev_project_id.empty()) {
    return false;
  }
  StartupQueueRow row;
  row.id = OpaqueToken("q1-");
  row.kind = std::string(kind);
  row.dev_project_id = std::string(dev_project_id);
  row.text = std::string(text);
  row.authority = std::string(authority);
  row.sequence = ++profile->next_queue_sequence;
  row.created_navigation = document.navigation_id;
  if (scope) {
    row.scope = std::move(scope);
    row.stage = "queued";
    row.navigation_id = document.navigation_id;
  } else {
    row.stage = "draft";
  }
  profile->queue.push_back(std::move(row));
  return true;
}

bool StartupSession::EnqueueWorkspaceStartupRequest(
    const StartupDocument& document,
    std::string_view kind,
    std::string_view text,
    std::optional<Scope> scope,
    std::string_view dev_project_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!WorkspaceQueueDocumentOk(document) || !document.visible ||
      document.path == "/composer" || !KnownKind(kind) || text.empty() ||
      text.size() > kMaxRequestChars ||
      !SameScope(scope, *document.workspace_scope) ||
      document.navigation_id <= 0) {
    return false;
  }
  // Workspace queue ownership comes from the live child key and scope;
  // renderer-supplied profile display handles are never copied into this path.
  if (kind == "dev") {
    if (!ValidDevProjectId(dev_project_id)) {
      return false;
    }
  } else if (!dev_project_id.empty()) {
    return false;
  }
  WorkspaceQueue& queue = workspace_queues_[*document.workspace_window_key];
  if (queue.authority.empty()) {
    queue.scope = *document.workspace_scope;
    queue.authority = OpaqueToken("wq1-");
  }
  if (queue.scope != *document.workspace_scope) {
    return false;
  }
  StartupQueueRow row;
  row.id = OpaqueToken("q1-");
  row.kind = std::string(kind);
  row.dev_project_id = std::string(dev_project_id);
  row.text = std::string(text);
  row.authority = queue.authority;
  row.scope = queue.scope;
  row.sequence = ++queue.next_sequence;
  row.stage = "queued";
  row.created_navigation = document.navigation_id;
  row.navigation_id = document.navigation_id;
  queue.rows.push_back(std::move(row));
  return true;
}

bool StartupSession::EnqueueStartupFloorDev(const StartupDocument& document,
                                            const Scope& scope,
                                            std::string_view project_id,
                                            std::string_view text) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (document.workspace_window_key) {
    return EnqueueWorkspaceStartupFloorDev(document, scope, project_id, text);
  }
  Profile* profile = Find(document.profile_key);
  if (!profile || !IsStartupSurface(document, /*allow_dev=*/false) ||
      document.path != "/composer" || !document.visible ||
      document.navigation_id <= 0 ||
      !SameScope(VerifiedScope(document.profile_key), scope) ||
      profile->display_handle.empty() || !ValidDevProjectId(project_id) ||
      text.empty() || text.size() > kMaxRequestChars) {
    return false;
  }
  StartupQueueRow row;
  row.id = OpaqueToken("q1-");
  row.kind = "dev";
  row.dev_project_id = std::string(project_id);
  row.from_floor = true;
  row.text = std::string(text);
  row.authority = profile->display_handle;
  row.scope = scope;
  row.sequence = ++profile->next_queue_sequence;
  row.stage = "queued";
  row.created_navigation = document.navigation_id;
  row.navigation_id = document.navigation_id;
  profile->queue.push_back(std::move(row));
  return true;
}

bool StartupSession::EnqueueWorkspaceStartupFloorDev(
    const StartupDocument& document,
    const Scope& scope,
    std::string_view project_id,
    std::string_view text) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!WorkspaceQueueDocumentOk(document) ||
      !SameScope(document.workspace_scope, scope) ||
      document.path != "/composer" || !document.visible ||
      document.navigation_id <= 0 || !ValidDevProjectId(project_id) ||
      text.empty() || text.size() > kMaxRequestChars) {
    return false;
  }
  WorkspaceQueue& queue = workspace_queues_[*document.workspace_window_key];
  if (queue.authority.empty()) {
    queue.scope = scope;
    queue.authority = OpaqueToken("wq1-");
  }
  if (queue.scope != scope) {
    return false;
  }
  StartupQueueRow row;
  row.id = OpaqueToken("q1-");
  row.kind = "dev";
  row.dev_project_id = std::string(project_id);
  row.from_floor = true;
  row.text = std::string(text);
  row.authority = queue.authority;
  row.scope = scope;
  row.sequence = ++queue.next_sequence;
  row.stage = "queued";
  row.created_navigation = document.navigation_id;
  row.navigation_id = document.navigation_id;
  queue.rows.push_back(std::move(row));
  return true;
}

std::optional<std::string> StartupSession::InspectStartupRequest(
    const StartupDocument& document,
    bool allow_dev,
    std::string_view id,
    std::string_view authority) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (document.workspace_window_key) {
    if (!WorkspaceQueueDocumentOk(document)) {
      return std::nullopt;
    }
    const auto found = workspace_queues_.find(*document.workspace_window_key);
    if (found == workspace_queues_.end() ||
        found->second.scope != *document.workspace_scope) {
      return std::nullopt;
    }
    const auto row =
        std::ranges::find(found->second.rows, id, &StartupQueueRow::id);
    if (row == found->second.rows.end() ||
        !SameBytes(row->authority, found->second.authority) ||
        row->stage == "canceled" || !row->scope ||
        *row->scope != found->second.scope) {
      return std::nullopt;
    }
    return row->text;
  }
  Profile* profile = Find(document.profile_key);
  StartupQueueRow* row = FindQueueRow(profile, id);
  if (!profile || !row || !QueueDocumentOk(document, allow_dev) ||
      !SameBytes(authority, row->authority) ||
      !SameBytes(authority, profile->display_handle) ||
      (row->kind == "dev" &&
       (!profile->scope || !SameScope(row->scope, *profile->scope)))) {
    return std::nullopt;
  }
  return row->text;
}

bool StartupSession::CancelStartupRequest(const StartupDocument& document,
                                          bool allow_dev,
                                          std::string_view id,
                                          std::string_view authority) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (document.workspace_window_key) {
    return false;
  }
  Profile* profile = Find(document.profile_key);
  StartupQueueRow* row = FindQueueRow(profile, id);
  if (!profile || !row || !QueueDocumentOk(document, allow_dev) ||
      !SameBytes(authority, row->authority) ||
      !SameBytes(authority, profile->display_handle)) {
    return false;
  }
  // The request may already have reached the engine. A stale Cancel action
  // cannot discard a submission or its reconciliation lease.
  if (row->stage == "accepted" ||
      (row->kind != "connect" &&
       (row->stage == "sending" || row->stage == "checking" ||
        !row->lease.empty()))) {
    return false;
  }
  row->stage = "canceled";
  row->text.clear();
  row->lease.clear();
  row->page_json.clear();
  return true;
}

std::optional<WorkspaceQueueCancel> StartupSession::BeginWorkspaceQueueCancel(
    const StartupDocument& document,
    std::string_view id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!WorkspaceQueueDocumentOk(document) || !document.visible) {
    return std::nullopt;
  }
  const auto found = workspace_queues_.find(*document.workspace_window_key);
  if (found == workspace_queues_.end() ||
      found->second.scope != *document.workspace_scope) {
    return std::nullopt;
  }
  auto row = std::ranges::find(found->second.rows, id, &StartupQueueRow::id);
  if (row == found->second.rows.end() ||
      !SameBytes(row->authority, found->second.authority) ||
      row->scope != found->second.scope || row->stage == "accepted" ||
      row->stage == "canceled" || row->stage == "sending" ||
      row->stage == "checking" || !row->lease.empty()) {
    return std::nullopt;
  }
  row->workspace_cancel_pending = true;
  auto pinned =
      row->workspace_child ? row->workspace_child->Read() : std::nullopt;
  return WorkspaceQueueCancel{
      .transport =
          pinned ? std::move(pinned->transport) : WorkspaceQueueTransport(),
      .note_only_connect =
          row->kind == "connect" && !row->workspace_connect_handed_off};
}

void StartupSession::FinishWorkspaceQueueCancel(
    const base::UnguessableToken& workspace_key,
    std::string_view id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = workspace_queues_.find(workspace_key);
  if (found == workspace_queues_.end()) {
    return;
  }
  auto row = std::ranges::find(found->second.rows, id, &StartupQueueRow::id);
  if (row == found->second.rows.end() || !row->workspace_cancel_pending) {
    return;
  }
  row->workspace_cancel_pending = false;
  row->stage = "canceled";
  std::ranges::fill(row->text, '\0');
  row->text.clear();
  row->source.clear();
  row->page_json.clear();
  row->approval_proof.clear();
  row->workspace_child.reset();
}

bool StartupSession::BindStartupRequest(const StartupDocument& document,
                                        bool allow_dev,
                                        std::string_view id,
                                        std::string_view authority,
                                        const Scope& scope) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (document.workspace_window_key) {
    if (!WorkspaceQueueDocumentOk(document) ||
        !SameScope(document.workspace_scope, scope) ||
        document.navigation_id <= 0) {
      return false;
    }
    const auto found = workspace_queues_.find(*document.workspace_window_key);
    if (found == workspace_queues_.end() || found->second.scope != scope) {
      return false;
    }
    auto row = std::ranges::find(found->second.rows, id, &StartupQueueRow::id);
    if (row == found->second.rows.end() ||
        !SameBytes(row->authority, found->second.authority) || !row->scope ||
        *row->scope != scope || row->workspace_cancel_pending ||
        row->stage != "draft") {
      return false;
    }
    row->navigation_id = document.navigation_id;
    row->stage = "queued";
    return true;
  }
  Profile* profile = Find(document.profile_key);
  StartupQueueRow* row = FindQueueRow(profile, id);
  if (!profile || !row || !QueueDocumentOk(document, allow_dev) ||
      !SameBytes(authority, row->authority) ||
      !SameBytes(authority, profile->display_handle) ||
      (row->stage != "draft" && row->stage != "needs-source") ||
      (row->kind == "dev" && !SameScope(row->scope, scope)) ||
      !IsValidScope(scope) || (profile->scope && *profile->scope != scope) ||
      document.navigation_id <= 0) {
    return false;
  }
  row->scope = scope;
  row->navigation_id = document.navigation_id;
  row->stage = "queued";
  return true;
}

bool StartupSession::RefreshStartupSource(const StartupDocument& document,
                                          bool allow_dev,
                                          std::string_view id,
                                          std::string_view authority,
                                          const Scope& scope) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (document.workspace_window_key) {
    return RefreshWorkspaceStartupSource(document, id, scope);
  }
  Profile* profile = Find(document.profile_key);
  StartupQueueRow* row = FindQueueRow(profile, id);
  if (!profile || !row || !QueueDocumentOk(document, allow_dev) ||
      !SameBytes(authority, row->authority) ||
      !SameBytes(authority, profile->display_handle) ||
      !SameScope(row->scope, scope) || document.navigation_id <= 0 ||
      (row->stage != "needs-source" && row->stage != "queued")) {
    return false;
  }
  row->navigation_id = document.navigation_id;
  row->stage = "queued";
  return true;
}

void StartupSession::FinishStartupRequest(uintptr_t profile_key,
                                          std::string_view lease,
                                          std::string_view stage,
                                          std::string_view receipt_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  if (!profile || lease.empty()) {
    return;
  }
  StartupQueueRow* row = nullptr;
  for (StartupQueueRow& candidate : profile->queue) {
    if (candidate.lease == lease) {
      row = &candidate;
      break;
    }
  }
  if (!row) {
    return;
  }
  row->lease.clear();
  const auto dev_navigation =
      std::exchange(row->dev_lease_navigation_id, std::nullopt);
  if (!SameBytes(row->authority, profile->display_handle) || !row->scope ||
      !IsValidScope(*row->scope)) {
    row->stage = "checking";
    return;
  }
  if (row->kind == "dev" && stage == "queued" &&
      dev_navigation != row->navigation_id) {
    row->stage = "needs-source";
    return;
  }
  if (stage == "queued" || stage == "checking" || stage == "needs-source" ||
      stage == "conflict") {
    row->stage = std::string(stage);
    return;
  }
  if (stage == "accepted" && !receipt_id.empty() && receipt_id.size() <= 512) {
    row->stage = "accepted";
    row->text.clear();
    return;
  }
  row->stage = "checking";
}

void StartupSession::FinishWorkspaceStartupRequest(
    const base::UnguessableToken& workspace_key,
    std::string_view lease,
    std::string_view stage,
    std::string_view receipt_id,
    bool native_execution) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto found = workspace_queues_.find(workspace_key);
  if (found == workspace_queues_.end() || lease.empty()) {
    return;
  }
  auto row =
      std::ranges::find(found->second.rows, lease, &StartupQueueRow::lease);
  if (row == found->second.rows.end() ||
      (WorkspaceEngineKind(row->kind) && !native_execution)) {
    return;
  }
  row->lease.clear();
  row->page_json.clear();
  const auto dev_navigation =
      std::exchange(row->dev_lease_navigation_id, std::nullopt);
  if (!row->scope || *row->scope != found->second.scope) {
    row->stage = "checking";
    return;
  }
  if (row->kind == "dev" && stage == "queued" &&
      dev_navigation != row->navigation_id) {
    row->stage = "needs-source";
    return;
  }
  if (stage == "queued" || stage == "checking" || stage == "needs-source" ||
      stage == "conflict") {
    row->stage = std::string(stage);
    return;
  }
  if (stage == "accepted" && !receipt_id.empty() && receipt_id.size() <= 512) {
    row->stage = "accepted";
    std::ranges::fill(row->text, '\0');
    row->text.clear();
    row->approval_proof.clear();
    row->workspace_child.reset();
    return;
  }
  row->stage = "checking";
}

bool StartupSession::RefreshWorkspaceStartupSource(
    const StartupDocument& document,
    std::string_view id,
    const Scope& scope) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!WorkspaceQueueDocumentOk(document) ||
      !SameScope(document.workspace_scope, scope) ||
      document.navigation_id <= 0) {
    return false;
  }
  auto found = workspace_queues_.find(*document.workspace_window_key);
  if (found == workspace_queues_.end() || found->second.scope != scope) {
    return false;
  }
  auto row = std::ranges::find(found->second.rows, id, &StartupQueueRow::id);
  if (row == found->second.rows.end() ||
      !SameBytes(row->authority, found->second.authority) ||
      !SameScope(row->scope, scope) || row->workspace_cancel_pending ||
      row->kind == "connect" ||
      (row->stage != "needs-source" && row->stage != "queued")) {
    return false;
  }
  if (!row->approval_proof.empty() &&
      row->navigation_id != document.navigation_id) {
    if (row->stage != "needs-source") {
      return false;
    }
    // A retired claim may have pinned its request ID to the old document.
    // Rebinding an explicitly unresolved source starts a fresh claim.
    row->id = OpaqueToken("q1-");
    row->approval_proof.clear();
    row->workspace_child.reset();
  }
  row->navigation_id = document.navigation_id;
  row->stage = "queued";
  return true;
}

QueueClaimDecision StartupSession::BeginQueueClaim(
    const StartupDocument& document,
    bool allow_dev,
    std::string_view id,
    std::string_view stage,
    std::string_view authority,
    std::string_view principal,
    std::string_view workspace,
    int64_t navigation_at_send) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (document.workspace_window_key) {
    return BeginWorkspaceQueueClaim(document, id, stage, authority, principal,
                                    workspace, navigation_at_send);
  }
  QueueClaimDecision decision;
  Profile* profile = Find(document.profile_key);
  StartupQueueRow* row = FindQueueRow(profile, id);
  if (!profile || !row || !QueueDocumentOk(document, allow_dev) ||
      !SameBytes(authority, row->authority) ||
      !SameBytes(authority, profile->display_handle) ||
      row->stage == "canceled" || row->stage == "accepted" ||
      !SameScope(row->scope,
                 Scope{std::string(principal), std::string(workspace)})) {
    return decision;
  }
  // Signing in again can restore the same scope under a new authority.
  // A lease from the retired authority must not block that queue.
  for (const StartupQueueRow& candidate : profile->queue) {
    if (!candidate.lease.empty() && SameBytes(candidate.authority, authority)) {
      return decision;
    }
  }
  const bool is_dev = row->kind == "dev";
  if (is_dev && (!IsFeedFirstDocument(document, /*allow_dev=*/false) ||
                 !SameScope(VerifiedScope(document.profile_key), *row->scope) ||
                 navigation_at_send != document.navigation_id ||
                 document.navigation_id <= 0)) {
    return decision;
  }
  if (stage == "checking") {
    if (is_dev) {
      if (row->stage != "checking") {
        return decision;
      }
      row->stage = "sending";
      row->dev_lease_navigation_id = document.navigation_id;
      decision.navigation_id = document.navigation_id;
    }
    row->lease = OpaqueToken("l1-");
    row->page_json = PageClaimJson(*row, false);
    decision.send =
        is_dev ? QueueClaimSend::kDirectDev : QueueClaimSend::kReady;
    decision.page_json = row->page_json;
    return decision;
  }
  if (stage != "queued" || row->stage != "queued" || !row->navigation_id ||
      document.navigation_id <= 0) {
    return decision;
  }
  // A floor intent is already authorized for this exact project and scope.
  // Its first current packaged Feed claim takes over the document custody.
  const bool first_floor_claim =
      row->from_floor && *row->navigation_id == row->created_navigation;
  if (!first_floor_claim && *row->navigation_id != document.navigation_id) {
    if (!row->from_floor) {
      row->stage = "needs-source";
    }
    return decision;
  }
  StartupQueueRow* head = nullptr;
  for (StartupQueueRow& candidate : profile->queue) {
    if (candidate.stage != "queued" || candidate.kind != row->kind ||
        !SameBytes(candidate.authority, authority) ||
        !SameScope(candidate.scope, *row->scope)) {
      continue;
    }
    if (!head || candidate.sequence < head->sequence) {
      head = &candidate;
    }
  }
  if (head != row) {
    return decision;
  }
  if (is_dev) {
    if (first_floor_claim) {
      row->navigation_id = document.navigation_id;
    }
    row->source = base::StrCat({document.origin, document.path});
    row->lease = OpaqueToken("l1-");
    row->dev_lease_navigation_id = document.navigation_id;
    row->page_json = PageClaimJson(*row, true);
    row->stage = "sending";
    decision.send = QueueClaimSend::kDirectDev;
    decision.page_json = row->page_json;
    decision.navigation_id = document.navigation_id;
    return decision;
  }
  std::optional<DocumentClaim> claim = MintDocumentClaim(
      document, allow_dev, principal, workspace, process_nonce_hex_,
      profile->profile_nonce, row->id, row->kind, row->text);
  if (!claim) {
    return decision;
  }
  row->source = claim->source;
  if (row->approval_proof.empty()) {
    row->approval_proof = OpaqueToken("l1-");
  }
  row->lease = row->approval_proof;
  row->page_json = PageClaimJson(*row, true);
  row->stage = "sending";
  if (navigation_at_send != document.navigation_id) {
    row->stage = "queued";
    row->lease.clear();
    row->page_json.clear();
    row->source.clear();
    return decision;
  }
  decision.send = QueueClaimSend::kPost;
  decision.page_json = row->page_json;
  // The page key stays `lease`. The engine field is `approvalProof`.
  claim->approval_proof = row->lease;
  decision.wire_json = DocumentClaimJson(*claim);
  decision.navigation_id = document.navigation_id;
  return decision;
}

QueueClaimDecision StartupSession::BeginWorkspaceQueueClaim(
    const StartupDocument& document,
    std::string_view id,
    std::string_view stage,
    std::string_view authority,
    std::string_view principal,
    std::string_view workspace,
    int64_t navigation_at_send) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  (void)authority;
  QueueClaimDecision decision;
  if (!WorkspaceQueueDocumentOk(document) || !document.visible ||
      document.path == "/composer" ||
      !SameScope(document.workspace_scope,
                 Scope{std::string(principal), std::string(workspace)}) ||
      navigation_at_send != document.navigation_id ||
      document.navigation_id <= 0) {
    return decision;
  }
  auto found = workspace_queues_.find(*document.workspace_window_key);
  if (found == workspace_queues_.end() ||
      found->second.scope != *document.workspace_scope) {
    return decision;
  }
  WorkspaceQueue& queue = found->second;
  auto row_it = std::ranges::find(queue.rows, id, &StartupQueueRow::id);
  if (row_it == queue.rows.end() || !row_it->scope ||
      row_it->workspace_cancel_pending ||
      row_it->workspace_connect_handed_off ||
      !SameBytes(row_it->authority, queue.authority) ||
      !SameScope(row_it->scope, queue.scope) || row_it->stage == "canceled" ||
      row_it->stage == "accepted") {
    return decision;
  }
  if (std::ranges::any_of(queue.rows, [](const StartupQueueRow& candidate) {
        return !candidate.lease.empty();
      })) {
    return decision;
  }
  const bool is_dev = row_it->kind == "dev";
  const bool checking = stage == "checking";
  const bool generic = WorkspaceEngineKind(row_it->kind);
  if (generic &&
      std::ranges::any_of(queue.rows, [&](const StartupQueueRow& candidate) {
        return candidate.kind == row_it->kind &&
               candidate.sequence < row_it->sequence &&
               (candidate.stage == "queued" || candidate.stage == "checking" ||
                candidate.stage == "needs-source");
      })) {
    return decision;
  }
  if (checking && generic) {
    if (row_it->stage != "checking" || !row_it->navigation_id ||
        !row_it->workspace_child) {
      return decision;
    }
    row_it->lease = OpaqueToken("l1-");
    row_it->stage = "sending";
    row_it->dev_lease_navigation_id = document.navigation_id;
    decision.send = QueueClaimSend::kWorkspace;
    decision.navigation_id = document.navigation_id;
    decision.workspace_claim =
        WorkspaceQueueClaim{.scope = queue.scope,
                            .request_id = row_it->id,
                            .kind = row_it->kind,
                            .lease = row_it->lease,
                            .source_navigation = *row_it->navigation_id,
                            .current_navigation = document.navigation_id,
                            .checking = true,
                            .child = row_it->workspace_child,
                            .latest_child = queue.latest_child};
    return decision;
  }
  if (stage == "checking") {
    if (!is_dev || row_it->stage != "checking") {
      return decision;
    }
    row_it->stage = "sending";
    row_it->dev_lease_navigation_id = document.navigation_id;
    row_it->lease = OpaqueToken("l1-");
    row_it->page_json = PageClaimJson(*row_it, false);
    decision.send = QueueClaimSend::kDirectDev;
    decision.page_json = row_it->page_json;
    decision.navigation_id = document.navigation_id;
    return decision;
  }
  if (stage != "queued" || row_it->stage != "queued" ||
      !row_it->navigation_id ||
      (*row_it->navigation_id != document.navigation_id &&
       !(row_it->from_floor && is_dev &&
         *row_it->navigation_id == row_it->created_navigation))) {
    return decision;
  }
  StartupQueueRow* head = nullptr;
  for (StartupQueueRow& candidate : queue.rows) {
    if (candidate.stage != "queued" || candidate.kind != row_it->kind ||
        !SameScope(candidate.scope, queue.scope)) {
      continue;
    }
    if (!head || candidate.sequence < head->sequence) {
      head = &candidate;
    }
  }
  if (head != &*row_it) {
    return decision;
  }
  std::string_view path = document.path;
  std::string_view query = document.query;
  if (!is_dev) {
    if (!row_it->workspace_child) {
      row_it->workspace_child = base::MakeRefCounted<WorkspaceQueueChildPin>();
    }
    // Match the engine's startup_surface_source projection.
    if (path.ends_with('/')) {
      path.remove_suffix(1);
    }
    query = base::TrimWhitespaceASCII(query, base::TRIM_ALL);
    while (query.starts_with('?')) {
      query.remove_prefix(1);
    }
  }
  auto source = base::StrCat({document.origin, path});
  if (!is_dev && !query.empty()) {
    base::StrAppend(&source, {"?", query});
  }
  if (!is_dev && source.size() > 512) {
    row_it->stage = "needs-source";
    return decision;
  }
  row_it->navigation_id = document.navigation_id;
  row_it->source = std::move(source);
  if (is_dev) {
    row_it->lease = OpaqueToken("l1-");
  } else {
    if (row_it->approval_proof.empty()) {
      row_it->approval_proof = OpaqueToken("l1-");
    }
    row_it->lease = row_it->approval_proof;
  }
  row_it->dev_lease_navigation_id = document.navigation_id;
  if (!generic) {
    row_it->page_json = PageClaimJson(*row_it, true);
  }
  row_it->stage = "sending";
  if (!is_dev) {
    auto document_json = base::WriteJson(
        base::DictValue()
            .Set("origin", document.origin)
            .Set("path", document.path)
            .Set("query", document.query)
            .Set("navigationId", base::NumberToString(document.navigation_id))
            .Set("requestId", row_it->id)
            .Set("operation", row_it->kind)
            .Set("intent", row_it->text)
            .Set("approvalProof", row_it->lease));
    decision.send = QueueClaimSend::kWorkspace;
    decision.navigation_id = document.navigation_id;
    decision.workspace_claim =
        WorkspaceQueueClaim{.scope = queue.scope,
                            .request_id = row_it->id,
                            .kind = row_it->kind,
                            .lease = row_it->lease,
                            .source = row_it->source,
                            .intent = row_it->text,
                            .document_json = document_json.value_or(""),
                            .source_navigation = document.navigation_id,
                            .current_navigation = document.navigation_id,
                            .child = row_it->workspace_child,
                            .latest_child = queue.latest_child};
    return decision;
  }
  decision.send = QueueClaimSend::kDirectDev;
  decision.page_json = row_it->page_json;
  decision.navigation_id = document.navigation_id;
  return decision;
}

QueueClaimDecision StartupSession::BeginNextWorkspaceQueueClaim(
    const StartupDocument& document) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!WorkspaceQueueDocumentOk(document) || !document.visible) {
    return {};
  }
  const auto found = workspace_queues_.find(*document.workspace_window_key);
  if (found == workspace_queues_.end() ||
      found->second.scope != *document.workspace_scope) {
    return {};
  }
  for (const auto& row : found->second.rows) {
    if (!WorkspaceEngineKind(row.kind) ||
        (row.stage != "queued" && row.stage != "checking")) {
      continue;
    }
    auto decision = BeginWorkspaceQueueClaim(
        document, row.id, row.stage, {}, found->second.scope.principal,
        found->second.scope.workspace, document.navigation_id);
    if (decision.send == QueueClaimSend::kWorkspace) {
      return decision;
    }
  }
  return {};
}

std::string StartupSession::FinishQueueClaim(uintptr_t profile_key,
                                             std::string_view id,
                                             int64_t minted_navigation,
                                             int64_t current_navigation,
                                             std::optional<int> status) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  StartupQueueRow* row = FindQueueRow(profile, id);
  if (!profile || !row || row->stage != "sending" ||
      !SameBytes(row->authority, profile->display_handle)) {
    return std::string();
  }
  if (current_navigation != minted_navigation) {
    NoteRetiredNavigation(profile_key, minted_navigation);
    row->stage = "needs-source";
    row->lease.clear();
    row->page_json.clear();
    return std::string();
  }
  if (!status || *status < 200 || *status >= 300) {
    row->stage = "queued";
    row->lease.clear();
    row->page_json.clear();
    row->source.clear();
    return std::string();
  }
  return row->page_json;
}

std::string StartupSession::FinishWorkspaceQueueClaim(
    const base::UnguessableToken& workspace_key,
    std::string_view lease,
    const WorkspaceQueueResult& result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto found = workspace_queues_.find(workspace_key);
  if (found == workspace_queues_.end()) {
    return {};
  }
  auto& rows = found->second.rows;
  auto row = std::ranges::find(rows, lease, &StartupQueueRow::lease);
  if (row == rows.end() || row->stage != "sending" || row->lease.empty() ||
      !SameBytes(row->authority, found->second.authority)) {
    return {};
  }
  if (result.stage == "noted" && row->kind == "connect") {
    row->workspace_connect_handed_off = true;
    return row->page_json;
  }
  if (result.release_child && row->workspace_child) {
    row->workspace_child->Store(std::nullopt);
  }
  FinishWorkspaceStartupRequest(workspace_key, lease, result.stage,
                                result.receipt_id, /*native_execution=*/true);
  return {};
}

void StartupSession::DiscardUnsentQueueClaim(uintptr_t profile_key,
                                             std::string_view id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  StartupQueueRow* row = FindQueueRow(profile, id);
  if (!profile || !row || row->stage != "sending") {
    return;
  }
  row->stage = "queued";
  row->lease.clear();
  row->page_json.clear();
  row->source.clear();
}

void StartupSession::RetireQueuedDevSource(uintptr_t profile_key,
                                           int64_t navigation_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  if (!profile || navigation_id <= 0) {
    return;
  }
  for (StartupQueueRow& row : profile->queue) {
    if (row.kind == "dev" && row.stage == "queued" && row.lease.empty() &&
        row.navigation_id == navigation_id) {
      row.stage = "needs-source";
    }
  }
}

void StartupSession::RetireWorkspaceQueuedSource(
    const base::UnguessableToken& workspace_key,
    int64_t navigation_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto found = workspace_queues_.find(workspace_key);
  if (found == workspace_queues_.end() || navigation_id <= 0) {
    return;
  }
  for (StartupQueueRow& row : found->second.rows) {
    if (!row.from_floor && row.stage == "queued" && row.lease.empty() &&
        row.navigation_id == navigation_id && row.scope &&
        *row.scope == found->second.scope &&
        SameBytes(row.authority, found->second.authority)) {
      if (row.kind == "connect") {
        row.stage = "canceled";
        std::ranges::fill(row.text, '\0');
        row.text.clear();
        row.approval_proof.clear();
        continue;
      }
      row.stage = "needs-source";
    }
  }
}

void StartupSession::DemoteSendingQueueClaims(uintptr_t profile_key,
                                              int64_t navigation_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  if (!profile || navigation_id <= 0) {
    return;
  }
  for (StartupQueueRow& row : profile->queue) {
    const auto lease_navigation =
        row.kind == "dev" ? row.dev_lease_navigation_id : row.navigation_id;
    if (row.kind == "connect" && row.navigation_id == navigation_id &&
        row.stage != "accepted" && row.stage != "canceled") {
      // A saved engine offer has its own exact identity. A replacement
      // document requests a fresh claim and never drains this as work.
      row.stage = "canceled";
      row.text.clear();
      row.lease.clear();
      row.page_json.clear();
    } else if (row.stage == "sending" && lease_navigation == navigation_id) {
      row.stage = "checking";
      row.lease.clear();
      row.page_json.clear();
      row.dev_lease_navigation_id.reset();
    }
  }
}

void StartupSession::DemoteWorkspaceSendingQueueClaims(
    const base::UnguessableToken& workspace_key,
    int64_t navigation_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto found = workspace_queues_.find(workspace_key);
  if (found == workspace_queues_.end() || navigation_id <= 0) {
    return;
  }
  for (StartupQueueRow& row : found->second.rows) {
    if (row.kind == "connect" && row.navigation_id == navigation_id &&
        row.stage != "accepted" && row.stage != "canceled") {
      row.stage = "canceled";
      std::ranges::fill(row.text, '\0');
      row.text.clear();
      row.lease.clear();
      row.page_json.clear();
      row.approval_proof.clear();
      continue;
    }
    const auto lease_navigation = row.dev_lease_navigation_id;
    if (row.stage == "sending" && lease_navigation == navigation_id) {
      row.stage = "checking";
      row.lease.clear();
      row.page_json.clear();
      row.dev_lease_navigation_id.reset();
    }
  }
}

}  // namespace magican::startup
