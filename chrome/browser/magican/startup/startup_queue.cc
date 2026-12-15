// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <algorithm>
#include <limits>
#include <utility>

#include "base/containers/span.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "crypto/random.h"
#include "crypto/secure_util.h"

namespace magican::startup {
namespace {

constexpr size_t kMaxRequestChars = 4096;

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
      const bool draft_here = row.stage == "draft" &&
                              row.created_navigation == document.navigation_id;
      const bool bound_here =
          row.navigation_id && *row.navigation_id == document.navigation_id;
      const bool awaiting_feed = row.from_floor && row.stage == "queued" &&
                                 row.navigation_id == row.created_navigation;
      const bool needs_source = row.stage == "needs-source" &&
                                row.kind == "dev" && row.scope &&
                                *row.scope == found->second.scope;
      if (awaiting_feed || draft_here || bound_here || needs_source ||
          (row.stage == "checking" && row.kind == "dev")) {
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

bool StartupSession::BindStartupRequest(const StartupDocument& document,
                                        bool allow_dev,
                                        std::string_view id,
                                        std::string_view authority,
                                        const Scope& scope) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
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
    std::string_view receipt_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto found = workspace_queues_.find(workspace_key);
  if (found == workspace_queues_.end() || lease.empty()) {
    return;
  }
  auto row =
      std::ranges::find(found->second.rows, lease, &StartupQueueRow::lease);
  if (row == found->second.rows.end()) {
    return;
  }
  row->lease.clear();
  const auto dev_navigation =
      std::exchange(row->dev_lease_navigation_id, std::nullopt);
  if (!row->scope || *row->scope != found->second.scope) {
    row->stage = "checking";
    return;
  }
  if (stage == "queued" && dev_navigation != row->navigation_id) {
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
  if (row == found->second.rows.end() || row->kind != "dev" ||
      !SameScope(row->scope, scope) ||
      (row->stage != "needs-source" && row->stage != "queued")) {
    return false;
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
  if (!WorkspaceQueueDocumentOk(document) ||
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
  if (row_it == queue.rows.end() || row_it->kind != "dev" || !row_it->scope ||
      !SameScope(row_it->scope, queue.scope) || row_it->stage == "canceled" ||
      row_it->stage == "accepted") {
    return decision;
  }
  if (std::ranges::any_of(queue.rows, [](const StartupQueueRow& candidate) {
        return !candidate.lease.empty();
      })) {
    return decision;
  }
  if (stage == "checking") {
    if (row_it->stage != "checking") {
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
      (*row_it->navigation_id != row_it->created_navigation &&
       *row_it->navigation_id != document.navigation_id)) {
    return decision;
  }
  StartupQueueRow* head = nullptr;
  for (StartupQueueRow& candidate : queue.rows) {
    if (candidate.stage != "queued" || candidate.kind != "dev" ||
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
  row_it->navigation_id = document.navigation_id;
  row_it->source = base::StrCat({document.origin, document.path});
  row_it->lease = OpaqueToken("l1-");
  row_it->dev_lease_navigation_id = document.navigation_id;
  row_it->page_json = PageClaimJson(*row_it, true);
  row_it->stage = "sending";
  decision.send = QueueClaimSend::kDirectDev;
  decision.page_json = row_it->page_json;
  decision.navigation_id = document.navigation_id;
  return decision;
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
    std::string_view id,
    int64_t minted_navigation,
    int64_t current_navigation,
    std::optional<int> status) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto found = workspace_queues_.find(workspace_key);
  if (found == workspace_queues_.end()) {
    return {};
  }
  auto& rows = found->second.rows;
  auto row = std::ranges::find(rows, id, &StartupQueueRow::id);
  if (row == rows.end() || row->stage != "sending" || row->lease.empty() ||
      !SameBytes(row->authority, found->second.authority)) {
    return {};
  }
  if (current_navigation != minted_navigation) {
    row->stage = "needs-source";
    row->lease.clear();
    row->page_json.clear();
    return {};
  }
  if (!status || *status < 200 || *status >= 300) {
    row->stage = "queued";
    row->lease.clear();
    row->page_json.clear();
    row->source.clear();
    return {};
  }
  return row->page_json;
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

void StartupSession::DiscardUnsentWorkspaceQueueClaim(
    const base::UnguessableToken& workspace_key,
    std::string_view id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto found = workspace_queues_.find(workspace_key);
  if (found == workspace_queues_.end()) {
    return;
  }
  auto row = std::ranges::find(found->second.rows, id, &StartupQueueRow::id);
  if (row == found->second.rows.end() || row->stage != "sending") {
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

void StartupSession::RetireWorkspaceQueuedDevSource(
    const base::UnguessableToken& workspace_key,
    int64_t navigation_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto found = workspace_queues_.find(workspace_key);
  if (found == workspace_queues_.end() || navigation_id <= 0) {
    return;
  }
  for (StartupQueueRow& row : found->second.rows) {
    if (row.kind == "dev" && row.stage == "queued" && row.lease.empty() &&
        row.navigation_id == navigation_id) {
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
    if (row.stage == "sending" &&
        row.dev_lease_navigation_id == navigation_id) {
      row.stage = "checking";
      row.lease.clear();
      row.page_json.clear();
      row.dev_lease_navigation_id.reset();
    }
  }
}

}  // namespace magican::startup
