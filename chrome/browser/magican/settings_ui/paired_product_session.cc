// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/paired_product_session.h"

#include <algorithm>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/iroh/pipe_supervisor.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"

namespace magican::settings_ui {
namespace {

constexpr size_t kMaxReplyBytes = 4096;
constexpr size_t kMaxProductReplyBytes = 256 * 1024;
constexpr size_t kMaxEventsReplyBytes = 64 * 1024;
constexpr size_t kMaxPageEvents = 64;
constexpr auto kMaxLifetime = base::Minutes(5);
constexpr char kGrantHeader[] = "X-Magican-Paired-Product-Grant";

bool PipeLive(const edge::EdgeSyncPipeAccess& access,
              const PairedProductBinding& binding,
              const startup::CustodyLiveness& live) {
  return live.data.load() &&
         settings::EngineRouteRevision() == binding.engine_route_revision &&
         access.lease && access.lease->IsLive() &&
         access.lease->effective_origin().SchemeIs("http") &&
         access.lease->effective_origin().host() == "127.0.0.1" &&
         !access.lease->peer_node_id().empty() && !access.bearer.empty() &&
         !access.device_id.empty();
}

bool Equals(const base::DictValue& dict,
            std::string_view name,
            std::string_view expected) {
  const auto* value = dict.FindString(name);
  return !expected.empty() && value && *value == expected;
}

std::optional<base::TimeTicks> ReadDeadline(const base::DictValue& dict,
                                            base::TimeTicks started) {
  const auto expiry = dict.FindInt("expires_in_ms");
  if (!expiry || *expiry <= 0 || *expiry > kMaxLifetime.InMilliseconds()) {
    return std::nullopt;
  }
  const auto deadline = started + base::Milliseconds(*expiry);
  return deadline > base::TimeTicks::Now() ? std::make_optional(deadline)
                                           : std::nullopt;
}

PairedProductState ReadState(const base::DictValue& dict) {
  if (Equals(dict, "state", "pending")) {
    return PairedProductState::kPending;
  }
  if (Equals(dict, "state", "approved")) {
    return PairedProductState::kApproved;
  }
  if (Equals(dict, "state", "denied")) {
    return PairedProductState::kDenied;
  }
  if (Equals(dict, "state", "revoked")) {
    return PairedProductState::kRevoked;
  }
  return PairedProductState::kUnavailable;
}

PairedProductState ReadFailure(int status, const base::DictValue& body) {
  if (status == 409 && Equals(body, "error", "paired_product_pending")) {
    return PairedProductState::kPending;
  }
  if (status == 403 && Equals(body, "error", "paired_product_denied")) {
    return PairedProductState::kDenied;
  }
  if (status == 403 && Equals(body, "error", "paired_product_revoked")) {
    return PairedProductState::kRevoked;
  }
  if (status == 410 && Equals(body, "error", "paired_product_expired")) {
    return PairedProductState::kExpired;
  }
  return PairedProductState::kUnavailable;
}

bool IsSharedRead(std::string_view name) {
  return name == "chat_live" || name == "chat_read" || name == "memory_live" ||
         name == "drops_live";
}

bool IsReadRoute(std::string_view name) {
  return name == "runs_live" || name == "drops_list" ||
         name == "memory_search" || name == "chat_detail" || IsSharedRead(name);
}

std::optional<base::flat_set<std::string>> ReadRouteManifest(
    const base::ListValue& routes) {
  base::flat_set<std::string> accepted;
  if (routes.size() > 32) {
    return std::nullopt;
  }
  for (const auto& entry : routes) {
    const auto* route = entry.GetIfString();
    if (!route || route->empty() || route->size() > 64) {
      return std::nullopt;
    }
    if (IsReadRoute(*route) || *route == "events_page" ||
        *route == "chat_create" || *route == "chat_attachment_write" ||
        *route == "chat_enqueue") {
      accepted.insert(*route);
    }
  }
  return accepted;
}

bool IsOpaqueSelector(const std::string* value, size_t cap) {
  return value && !value->empty() && value->size() <= cap &&
         std::ranges::all_of(*value,
                             [](char c) { return c >= '!' && c <= '~'; });
}

bool ValidRead(std::string_view operation, const base::DictValue& input) {
  if (operation == "runs_live" || operation == "drops_list" ||
      operation == "chat_live" || operation == "memory_live" ||
      operation == "drops_live") {
    return input.empty();
  }
  if (operation == "chat_read") {
    const auto* id = input.FindString("session_id");
    return input.size() == 1 && id && !id->empty() && id->size() <= 128 &&
           std::ranges::all_of(*id, [](char ch) {
             return base::IsAsciiAlphaNumeric(ch) || ch == '-' || ch == '_';
           });
  }
  if (operation == "chat_detail") {
    return input.size() == 1 &&
           IsOpaqueSelector(input.FindString("session_id"), 256);
  }
  if (operation == "memory_search") {
    const auto* query = input.FindString("query");
    return input.size() == 1 && query && query->size() <= 2048 &&
           !base::TrimWhitespaceASCII(*query, base::TRIM_ALL).empty() &&
           base::IsStringUTF8(*query);
  }
  return false;
}

bool IsBoundedText(const base::DictValue& row,
                   std::string_view key,
                   size_t cap) {
  const auto* text = row.FindString(key);
  return text && text->size() <= cap;
}

bool ValidSharedRow(std::string_view operation, const base::DictValue& row) {
  if (operation == "chat_live") {
    return row.size() == 3 &&
           IsOpaqueSelector(row.FindString("session_id"), 128) &&
           IsBoundedText(row, "label", 256) && row.FindDouble("updated_at");
  }
  if (!IsBoundedText(row, "id", 256)) {
    return false;
  }
  if (operation == "chat_read") {
    return row.size() == 4 &&
           (Equals(row, "role", "user") || Equals(row, "role", "assistant")) &&
           IsBoundedText(row, "text", 1500) && row.FindDouble("created_at");
  }
  if (operation == "memory_live") {
    return row.size() == 3 && IsBoundedText(row, "text", 512) &&
           IsBoundedText(row, "kind", 80);
  }
  const auto* summary = row.Find("summary");
  return row.size() == 5 && IsBoundedText(row, "label", 256) &&
         IsBoundedText(row, "status", 32) && row.FindDouble("updated_at") &&
         summary && (summary->is_none() || IsBoundedText(row, "summary", 512));
}

bool ValidSharedSnapshot(std::string_view operation, const base::Value& value) {
  const auto* result = value.GetIfDict();
  const bool chat = operation == "chat_read";
  const auto* rows = result ? result->FindList("items") : nullptr;
  if (!result || result->size() != (chat ? 2u : 1u) || !rows ||
      rows->size() > 25u) {
    return false;
  }
  if (chat) {
    const auto* turn = result->Find("active_turn_id");
    if (!turn ||
        (!turn->is_none() && !IsOpaqueSelector(turn->GetIfString(), 256))) {
      return false;
    }
  }
  return std::ranges::all_of(*rows, [operation](const base::Value& event) {
    const auto* row = event.GetIfDict();
    return row && ValidSharedRow(operation, *row);
  });
}

bool ValidEventSelector(const base::DictValue& selector) {
  if (selector.size() != 3) {
    return false;
  }
  if (Equals(selector, "kind", "chat")) {
    return IsOpaqueSelector(selector.FindString("session_id"), 256) &&
           IsOpaqueSelector(selector.FindString("turn_id"), 256);
  }
  return Equals(selector, "kind", "run") &&
         IsOpaqueSelector(selector.FindString("task_id"), 160) &&
         IsOpaqueSelector(selector.FindString("execution_id"), 160);
}

bool ValidChatEvent(const base::DictValue& event) {
  if (event.size() != 2) {
    return false;
  }
  if (Equals(event, "kind", "chat_token")) {
    const auto* text = event.FindString("text");
    return text && !text->empty() && text->size() <= 1024 &&
           base::IsStringUTF8(*text);
  }
  const auto* status = event.FindString("status");
  return Equals(event, "kind", "chat_state") && status &&
         (*status == "running" || *status == "completed" ||
          *status == "stopped" || *status == "failed");
}

bool ValidRunEvent(const base::DictValue& event) {
  const auto* status = event.FindString("status");
  const auto completed = event.FindInt("completed_steps");
  const auto failed = event.FindInt("failed_steps");
  return event.size() == 4 && Equals(event, "kind", "run_state") && status &&
         (*status == "pending" || *status == "running" ||
          *status == "sleeping" || *status == "waiting_user" ||
          *status == "waiting_children" || *status == "paused" ||
          *status == "completed" || *status == "failed" ||
          *status == "cancelled") &&
         completed && *completed >= 0 && failed && *failed >= 0;
}

bool ValidEventPage(const base::ListValue& events, bool chat) {
  if (events.size() > (chat ? kMaxPageEvents : 1u)) {
    return false;
  }
  return std::ranges::all_of(events, [chat](const base::Value& event) {
    const auto* dict = event.GetIfDict();
    return dict && (chat ? ValidChatEvent(*dict) : ValidRunEvent(*dict));
  });
}

base::DictValue SessionBody(const base::Uuid& window,
                            const base::Uuid& request) {
  return base::DictValue()
      .Set("version", 1)
      .Set("request_id", request.AsLowercaseString())
      .Set("window", window.AsLowercaseString());
}

bool MatchesProductReply(const base::DictValue& reply,
                         const PairedProductBinding& binding,
                         const base::Uuid& window,
                         const base::Uuid& request) {
  return reply.FindInt("version") == 1 &&
         Equals(reply, "request_id", request.AsLowercaseString()) &&
         Equals(reply, "window", window.AsLowercaseString()) &&
         Equals(reply, "workspace_generation", binding.workspace_generation);
}

struct Response {
  int status;
  base::DictValue body;
};

std::optional<Response> PostPairedProduct(
    const edge::EdgeSyncPipeAccess& access,
    const PairedProductBinding& binding,
    std::string_view suffix,
    base::DictValue body,
    const startup::CustodyLiveness& live,
    const PairedProductGrant* grant = nullptr,
    size_t response_cap = kMaxReplyBytes,
    const startup::CustodyLiveness* document = nullptr,
    size_t request_cap = 4096,
    bool* dispatched = nullptr) {
  const auto is_live = [&] {
    return (!document || document->data.load()) &&
           PipeLive(access, binding, live);
  };
  if (!is_live() || !sync::IsValidSyncProfileId(binding.sync_profile) ||
      (grant && grant->deadline() <= base::TimeTicks::Now())) {
    return std::nullopt;
  }
  auto json = base::WriteJson(body);
  if (!json || json->size() > request_cap) {
    return std::nullopt;
  }
  credential::OutboundHttp request;
  request.method = "POST";
  request.url = access.lease->effective_origin()
                    .Resolve(base::StrCat({"/api/magician/v2/paired-product/",
                                           binding.sync_profile, suffix}))
                    .spec();
  request.headers = {{"Authorization", "Bearer " + access.bearer},
                     {"X-Magician-Device-Id", access.device_id},
                     {"Content-Type", "application/json"}};
  if (grant) {
    request.headers.emplace_back(kGrantHeader, grant->secret());
  }
  request.has_body = true;
  request.body = std::move(*json);
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(5));
  std::optional<credential::InboundHttp> response;
  if (is_live()) {
    if (dispatched) {
      *dispatched = true;
    }
    if (auto sent = transport->Send(request); sent) {
      response = std::move(*sent);
    }
  }
  for (auto& header : request.headers) {
    std::ranges::fill(header.second, '\0');
  }
  if (!response) {
    return std::nullopt;
  }
  auto parsed =
      is_live() && (!grant || grant->deadline() > base::TimeTicks::Now()) &&
              response->body.size() <= response_cap
          ? base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC)
          : std::nullopt;
  std::ranges::fill(response->body, '\0');
  if (!parsed) {
    return std::nullopt;
  }
  return Response{response->status, std::move(*parsed)};
}

}  // namespace

PairedProductGrant::PairedProductGrant(std::string secret,
                                       base::Uuid pairing_revision,
                                       base::TimeTicks deadline,
                                       base::flat_set<std::string> routes)
    : secret_(std::move(secret)),
      pairing_revision_(std::move(pairing_revision)),
      deadline_(deadline),
      routes_(std::move(routes)) {}

PairedProductGrant::~PairedProductGrant() {
  std::ranges::fill(secret_, '\0');
}

base::ListValue PairedProductGrant::ProjectRoutes() const {
  base::ListValue routes;
  for (const auto& route : routes_) {
    routes.Append(route);
  }
  return routes;
}

std::string_view PairedProductStateName(PairedProductState state) {
  switch (state) {
    case PairedProductState::kUnavailable:
      return "unavailable";
    case PairedProductState::kPending:
      return "pending";
    case PairedProductState::kApproved:
      return "approved";
    case PairedProductState::kDenied:
      return "denied";
    case PairedProductState::kRevoked:
      return "revoked";
    case PairedProductState::kExpired:
      return "expired";
  }
  return "unavailable";
}

bool SamePairedProductPipe(const edge::EdgeSyncPipeAccess& expected,
                           const edge::EdgeSyncPipeAccess& current) {
  return expected.lease && expected.lease->IsLive() &&
         current.lease == expected.lease &&
         current.engine_origin == expected.engine_origin &&
         current.owner_profile_path == expected.owner_profile_path &&
         current.device_id == expected.device_id &&
         current.bearer == expected.bearer;
}

PairedProductExchange PreparePairedProductSession(
    const edge::EdgeSyncPipeAccess& access,
    const PairedProductBinding& binding,
    const base::Uuid& window,
    const startup::CustodyLiveness& live,
    bool chat_write) {
  const auto started = base::TimeTicks::Now();
  auto body = base::DictValue()
                  .Set("binding", base::DictValue()
                                      .Set("sign_in_set", binding.sign_in_set)
                                      .Set("workspace_generation",
                                           binding.workspace_generation))
                  .Set("window", window.AsLowercaseString());
  if (chat_write) {
    body.Set("chat_write", true);
  }
  auto response =
      PostPairedProduct(access, binding, "/prepare", std::move(body), live);
  if (!response || response->status != 200 || response->body.size() != 4) {
    return {};
  }
  const auto* id = response->body.FindString("request_id");
  const auto request_id = id ? base::Uuid::ParseLowercase(*id) : base::Uuid();
  const auto deadline = ReadDeadline(response->body, started);
  const auto state = ReadState(response->body);
  if (!request_id.is_valid() || !deadline ||
      state == PairedProductState::kUnavailable ||
      !Equals(response->body, "comparison_code",
              base::ToUpperASCII(std::string_view(*id).substr(0, 8)))) {
    return {};
  }
  return {.state = state, .request_id = request_id, .deadline = *deadline};
}

PairedProductExchange CheckPairedProductSession(
    const edge::EdgeSyncPipeAccess& access,
    const PairedProductBinding& binding,
    const base::Uuid& window,
    const base::Uuid& request_id,
    scoped_refptr<PairedProductGrant> previous_grant,
    base::TimeTicks approval_deadline,
    const startup::CustodyLiveness& live) {
  const auto started = base::TimeTicks::Now();
  if (approval_deadline <= started ||
      (previous_grant && previous_grant->deadline() <= started)) {
    return {.state = PairedProductState::kExpired};
  }
  auto response = PostPairedProduct(
      access, binding, previous_grant ? "/session/status" : "/session",
      SessionBody(window, request_id), live, previous_grant.get());
  if (!response) {
    return {};
  }
  auto& body = response->body;
  // This secret can be present in a malformed response as well.
  std::string secret;
  if (auto* value = body.FindString("grant")) {
    secret = std::move(*value);
  }
  const auto state = response->status == 200
                         ? ReadState(body)
                         : ReadFailure(response->status, body);
  const auto* route = body.FindDict("route");
  const auto* routes = route ? route->FindList("product_routes") : nullptr;
  auto manifest = routes ? ReadRouteManifest(*routes) : std::nullopt;
  const auto* revision = body.FindString("pairing_revision");
  const auto pairing =
      revision ? base::Uuid::ParseLowercase(*revision) : base::Uuid();
  const auto deadline = ReadDeadline(body, started);
  const bool valid_grant =
      previous_grant ? !body.contains("grant") &&
                           pairing == previous_grant->pairing_revision()
                     : secret.size() == 64 &&
                           base::ContainsOnlyChars(secret, "0123456789abcdef");
  if (response->status != 200 || state != PairedProductState::kApproved ||
      body.FindInt("version") != 1 || !deadline || !pairing.is_valid() ||
      !Equals(body, "request_id", request_id.AsLowercaseString()) ||
      !Equals(body, "window", window.AsLowercaseString()) ||
      !Equals(body, "principal", binding.principal) ||
      !Equals(body, "workspace", binding.workspace) ||
      !Equals(body, "sign_in_set", binding.sign_in_set) ||
      !Equals(body, "workspace_generation", binding.workspace_generation) ||
      !Equals(body, "device_id", access.device_id) || !route || !manifest ||
      !Equals(*route, "transport", "device_pipe") ||
      !Equals(*route, "issuer", access.lease->peer_node_id()) || !valid_grant) {
    std::ranges::fill(secret, '\0');
    return {.state = response->status == 200 ? PairedProductState::kUnavailable
                                             : state};
  }
  auto expires = std::min(approval_deadline, *deadline);
  // Status can shorten the known lifetime, but never refreshes the grant.
  if (previous_grant) {
    expires = std::min(expires, previous_grant->deadline());
  }
  auto grant = base::MakeRefCounted<PairedProductGrant>(
      previous_grant ? previous_grant->secret() : std::move(secret), pairing,
      expires, std::move(*manifest));
  return {.state = PairedProductState::kApproved,
          .request_id = request_id,
          .deadline = expires,
          .grant = std::move(grant)};
}

std::optional<base::DictValue> ReadPairedProduct(
    const edge::EdgeSyncPipeAccess& access,
    const PairedProductBinding& binding,
    const base::Uuid& window,
    const base::Uuid& request_id,
    const PairedProductGrant& grant,
    const startup::CustodyLiveness& live,
    std::string_view operation,
    base::DictValue input,
    const startup::CustodyLiveness* document) {
  if (!grant.Allows(operation) || !ValidRead(operation, input)) {
    return std::nullopt;
  }
  auto response =
      PostPairedProduct(access, binding, "/product",
                        SessionBody(window, request_id)
                            .Set("operation", operation)
                            .Set("input", std::move(input)),
                        live, &grant, kMaxProductReplyBytes, document);
  if (!response || response->status != 200 ||
      !MatchesProductReply(response->body, binding, window, request_id) ||
      !Equals(response->body, "operation", operation)) {
    return std::nullopt;
  }
  auto result = response->body.Extract("result");
  if (!result || (!result->is_dict() && !result->is_list()) ||
      (IsSharedRead(operation) && !ValidSharedSnapshot(operation, *result))) {
    return std::nullopt;
  }
  return base::DictValue().Set("result", std::move(*result));
}

std::optional<base::DictValue> CreatePairedConversation(
    const edge::EdgeSyncPipeAccess& access,
    const PairedProductBinding& binding,
    const base::Uuid& window,
    const base::Uuid& request_id,
    const PairedProductGrant& grant,
    const startup::CustodyLiveness& live,
    const base::Uuid& operation_id) {
  constexpr char kOperation[] = "chat_create";
  if (!grant.Allows(kOperation) || !operation_id.is_valid()) {
    return std::nullopt;
  }
  auto response = PostPairedProduct(
      access, binding, "/product",
      SessionBody(window, request_id)
          .Set("operation", kOperation)
          .Set("operation_id", operation_id.AsLowercaseString())
          .Set("input", base::DictValue()),
      live, &grant);
  if (!response || response->status != 200 || response->body.size() != 6 ||
      !MatchesProductReply(response->body, binding, window, request_id) ||
      !Equals(response->body, "operation", kOperation)) {
    return std::nullopt;
  }
  auto* receipt = response->body.FindDict("result");
  const auto* id = receipt ? receipt->FindString("session_id") : nullptr;
  if (!receipt || receipt->size() != 2 ||
      !Equals(*receipt, "operation_id", operation_id.AsLowercaseString()) ||
      !id || !base::Uuid::ParseLowercase(*id).is_valid()) {
    return std::nullopt;
  }
  return base::DictValue().Set("result", std::move(*receipt));
}

std::optional<base::DictValue> ReadPairedProductEvents(
    const edge::EdgeSyncPipeAccess& access,
    const PairedProductBinding& binding,
    const base::Uuid& window,
    const base::Uuid& request_id,
    const PairedProductGrant& grant,
    const startup::CustodyLiveness& live,
    base::DictValue selector,
    std::optional<std::string> after,
    const startup::CustodyLiveness* document) {
  if (!grant.Allows("events_page") || !ValidEventSelector(selector) ||
      (after && !IsOpaqueSelector(&*after, 1024))) {
    return std::nullopt;
  }
  const bool chat = Equals(selector, "kind", "chat");
  auto body =
      SessionBody(window, request_id).Set("selector", std::move(selector));
  if (after) {
    body.Set("after", *after);
  }
  auto response =
      PostPairedProduct(access, binding, "/events", std::move(body), live,
                        &grant, kMaxEventsReplyBytes, document);
  if (!response) {
    return std::nullopt;
  }
  if (response->status == 409 && response->body.size() == 2 &&
      Equals(response->body, "error", "paired_product_cursor_gap") &&
      response->body.FindBool("restart_from_source").value_or(false)) {
    return base::DictValue().Set("restartFromSource", true);
  }
  if (response->status != 200 || response->body.size() != 6 ||
      !MatchesProductReply(response->body, binding, window, request_id)) {
    return std::nullopt;
  }
  auto next_cursor = response->body.Extract("next_cursor");
  auto* events = response->body.FindList("events");
  const auto* next = next_cursor ? next_cursor->GetIfString() : nullptr;
  if (!events || !ValidEventPage(*events, chat) || !next_cursor ||
      (!next_cursor->is_none() && !IsOpaqueSelector(next, 1024)) ||
      (after && next && *after == *next && !events->empty())) {
    return std::nullopt;
  }
  return base::DictValue()
      .Set("events", std::move(*events))
      .Set("nextCursor", std::move(*next_cursor));
}

namespace {

std::optional<Response> PostPairedChatWrite(
    const PairedChatPin& pin,
    const startup::CustodyLiveness& source,
    std::string_view route,
    std::string_view operation,
    std::string_view session,
    const base::Uuid& turn,
    base::DictValue body,
    size_t request_cap,
    bool* dispatched = nullptr) {
  if (!pin.grant || !pin.grant->Allows(operation) || !pin.request.is_valid() ||
      !pin.window.is_valid() || !turn.is_valid() || session.empty()) {
    return std::nullopt;
  }
  const auto turn_id = turn.AsLowercaseString();
  body.Set("session_id", session).Set("chat_turn_id", turn_id);
  return PostPairedProduct(
      pin.access, pin.binding,
      base::StrCat({route, "/", pin.request.AsLowercaseString(), "/",
                    pin.window.AsLowercaseString()}),
      std::move(body), *pin.window_live, pin.grant.get(), kMaxReplyBytes,
      &source, request_cap, dispatched);
}

std::optional<base::DictValue> ReadPairedChatWriteResult(
    Response response,
    const PairedChatPin& pin,
    std::string_view operation,
    std::string_view session,
    const base::Uuid& turn) {
  if (response.status != 200 || response.body.size() != 6 ||
      !MatchesProductReply(response.body, pin.binding, pin.window,
                           pin.request) ||
      !Equals(response.body, "operation", operation)) {
    return std::nullopt;
  }
  auto result = response.body.Extract("result");
  auto* value = result ? result->GetIfDict() : nullptr;
  if (!value || !Equals(*value, "session_id", session) ||
      !Equals(*value, "chat_turn_id", turn.AsLowercaseString())) {
    return std::nullopt;
  }
  return std::move(*value);
}

std::string_view PairedChatRejection(const Response& response) {
  // A transport status alone cannot establish that the exact enqueue actor
  // refused the turn. Only the fixed route's typed pre-admission errors
  // can be returned as a refusal.
  if (response.body.size() != 1) {
    return {};
  }
  if (response.status == 400 &&
      Equals(response.body, "error", "paired_product_invalid_input")) {
    return "invalid_input";
  }
  if (response.status == 410 &&
      Equals(response.body, "error", "paired_upload_retired")) {
    return "attachments_retired";
  }
  if (response.status == 413 &&
      Equals(response.body, "error", "paired_upload_too_large")) {
    return "attachments_too_large";
  }
  if (response.status == 429 &&
      Equals(response.body, "error", "paired_chat_queue_capacity")) {
    return "queue_full";
  }
  return {};
}

}  // namespace

std::optional<base::DictValue> PairedChatAttachment(
    const PairedChatPin& pin,
    const startup::CustodyLiveness& source,
    std::string_view session,
    const base::Uuid& turn,
    const base::Uuid& upload,
    base::DictValue operation) {
  if (!upload.is_valid()) {
    return std::nullopt;
  }
  constexpr size_t kFile = 4 * 1024 * 1024;
  constexpr size_t kMaxAttachmentRequest = ((kFile + 2) / 3) * 4 + 2048;
  const auto upload_id = upload.AsLowercaseString();
  constexpr std::string_view kOperation = "chat_attachment_write";
  auto response = PostPairedChatWrite(pin, source, "/chat-attachments",
                                      kOperation, session, turn,
                                      base::DictValue()
                                          .Set("upload_id", upload_id)
                                          .Set("input", std::move(operation)),
                                      kMaxAttachmentRequest);
  auto result = response ? ReadPairedChatWriteResult(std::move(*response), pin,
                                                     kOperation, session, turn)
                         : std::nullopt;
  if (!result || result->size() != 4 ||
      !Equals(*result, "upload_id", upload_id)) {
    return std::nullopt;
  }
  auto stage = result->Extract("stage");
  auto* fields = stage ? stage->GetIfDict() : nullptr;
  if (!fields) {
    return std::nullopt;
  }
  return std::move(*fields);
}

base::DictValue PairedChatSendRefused(std::string_view session,
                                      const base::Uuid& turn,
                                      std::string_view reason) {
  return base::DictValue()
      .Set("ok", false)
      .Set("outcome", "refused")
      .Set("sessionId", session)
      .Set("turnId", turn.AsLowercaseString())
      .Set("reason", reason);
}

std::optional<base::DictValue> EnqueuePairedChat(
    const PairedChatPin& pin,
    const startup::CustodyLiveness& source,
    std::string_view session,
    const base::Uuid& turn,
    std::string text,
    base::ListValue receipts) {
  constexpr std::string_view kOperation = "chat_enqueue";
  bool dispatched = false;
  auto response = PostPairedChatWrite(
      pin, source, "/chat-enqueue", kOperation, session, turn,
      base::DictValue()
          .Set("text", std::move(text))
          .Set("attachment_receipts", std::move(receipts)),
      8192, &dispatched);
  if (!dispatched) {
    return PairedChatSendRefused(session, turn, "unavailable");
  }
  if (!response) {
    return std::nullopt;
  }
  if (const auto refusal = PairedChatRejection(*response); !refusal.empty()) {
    return PairedChatSendRefused(session, turn, refusal);
  }
  auto result = ReadPairedChatWriteResult(std::move(*response), pin, kOperation,
                                          session, turn);
  const auto* receipt = result ? result->FindDict("queued") : nullptr;
  const auto* id = receipt ? receipt->FindString("id") : nullptr;
  const auto position = receipt ? receipt->FindInt("position") : std::nullopt;
  if (!result || result->size() != 3 || !id ||
      !base::Uuid::ParseLowercase(*id).is_valid() || !position ||
      *position < 1) {
    return std::nullopt;
  }
  return base::DictValue()
      .Set("ok", true)
      .Set("sessionId", session)
      .Set("turnId", turn.AsLowercaseString())
      .Set("queueId", *id)
      .Set("position", *position);
}

}  // namespace magican::settings_ui
