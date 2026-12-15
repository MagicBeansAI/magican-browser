// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/startup_types.h"

#include <cmath>
#include <limits>
#include <set>
#include <string>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/values.h"
#include "chrome/common/magican_feed_first_url.h"
#include "crypto/hash.h"
#include "url/gurl.h"

namespace magican::startup {
namespace {

bool IsLabel(std::string_view value) {
  return !value.empty() && value.size() <= kMaxLabelChars &&
         value.find_first_not_of(" \t\r\n") != std::string_view::npos;
}

GURL DocumentUrl(const StartupDocument& document) {
  std::string spec = document.origin;
  if (!document.path.empty()) {
    spec.append(document.path);
  }
  if (!document.query.empty()) {
    spec.push_back('?');
    spec.append(document.query);
  }
  return GURL(spec);
}

bool ParseCard(const base::Value& value, Card* card, std::set<std::string>* ids) {
  if (!value.is_dict()) {
    return false;
  }
  const base::DictValue& row = value.GetDict();
  const std::string* id = row.FindString("id");
  const std::string* title = row.FindString("title");
  const std::string* status = row.FindString("status");
  if (!id || !title || !status || !IsLabel(*id) || !IsLabel(*title) ||
      status->size() > kMaxStatusChars || !ids->insert(*id).second) {
    return false;
  }
  card->id = *id;
  card->title = *title;
  card->status = *status;
  if (const std::string* author = row.FindString("author");
      author && IsLabel(*author)) {
    card->author = *author;
  }
  if (const std::string* preview = row.FindString("preview");
      preview && IsLabel(*preview) && preview->size() <= 180) {
    card->preview = *preview;
  }
  return true;
}

bool ParseCards(const base::ListValue* list,
                size_t limit,
                std::vector<Card>* out) {
  if (!list || list->size() > limit) {
    return false;
  }
  std::set<std::string> ids;
  out->reserve(list->size());
  for (const base::Value& item : *list) {
    Card card;
    if (!ParseCard(item, &card, &ids)) {
      return false;
    }
    out->push_back(std::move(card));
  }
  return true;
}

}  // namespace

bool KeyQualifies(KeyKind kind) {
  return kind == KeyKind::kKeychain || kind == KeyKind::kSecretService ||
         kind == KeyKind::kKWallet;
}

std::optional<RecoveryState> ParseRecoveryState(std::string_view value) {
  if (value == "starting") {
    return RecoveryState::kStarting;
  }
  if (value == "alive") {
    return RecoveryState::kAlive;
  }
  if (value == "recovering") {
    return RecoveryState::kRecovering;
  }
  if (value == "exhausted") {
    return RecoveryState::kExhausted;
  }
  if (value == "stopped") {
    return RecoveryState::kStopped;
  }
  if (value == "unknown") {
    return RecoveryState::kUnknown;
  }
  return std::nullopt;
}

std::string_view RecoveryStateWire(RecoveryState state) {
  switch (state) {
    case RecoveryState::kStarting:
      return "starting";
    case RecoveryState::kAlive:
      return "alive";
    case RecoveryState::kRecovering:
      return "recovering";
    case RecoveryState::kExhausted:
      return "exhausted";
    case RecoveryState::kStopped:
      return "stopped";
    case RecoveryState::kUnknown:
      return "unknown";
  }
}

std::string_view DisplayModeWire(DisplayMode mode) {
  return mode == DisplayMode::kLite ? "lite" : "work";
}

bool IsValidScope(const Scope& scope) {
  return IsLabel(scope.principal) && IsLabel(scope.workspace);
}

std::string DigestHex(std::string_view bytes) {
  return base::HexEncodeLower(crypto::hash::Sha256(bytes));
}

std::optional<Projection> ParseProjection(std::string_view json) {
  if (json.size() > kMaxProjectionBytes) {
    return std::nullopt;
  }
  std::optional<base::DictValue> root =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!root) {
    return std::nullopt;
  }
  const std::optional<int> schema = root->FindInt("schema");
  const std::string* revision = root->FindString("revision");
  if (!schema || *schema != kProjectionSchema || !revision ||
      !IsLabel(*revision)) {
    return std::nullopt;
  }
  Projection projection;
  projection.revision = *revision;
  if (const std::string* owner_name = root->FindString("ownerName");
      owner_name && IsLabel(*owner_name)) {
    projection.owner_name = *owner_name;
  }
  if (const std::optional<double> saved_at = root->FindDouble("savedAt");
      saved_at && *saved_at > 0 && *saved_at <= 8.64e15 &&
      std::trunc(*saved_at) == *saved_at) {
    projection.saved_at = saved_at;
  }
  if (!ParseCards(root->FindList("feed"), kMaxFeedCards, &projection.feed) ||
      !ParseCards(root->FindList("drops"), kMaxDropCards, &projection.drops)) {
    return std::nullopt;
  }
  const base::ListValue* conversations = root->FindList("conversations");
  const base::ListValue* crew = root->FindList("crew");
  if (!conversations || conversations->size() > kMaxConversations || !crew ||
      crew->size() > kMaxCrew) {
    return std::nullopt;
  }
  std::set<std::string> conversation_ids;
  for (const base::Value& item : *conversations) {
    if (!item.is_dict()) {
      return std::nullopt;
    }
    const base::DictValue& row = item.GetDict();
    const std::string* id = row.FindString("id");
    const std::string* title = row.FindString("title");
    if (!id || !title || !IsLabel(*id) || !IsLabel(*title) ||
        !conversation_ids.insert(*id).second) {
      return std::nullopt;
    }
    projection.conversations.push_back(Conversation{*id, *title});
  }
  std::set<std::string> crew_ids;
  for (const base::Value& item : *crew) {
    if (!item.is_dict()) {
      return std::nullopt;
    }
    const base::DictValue& row = item.GetDict();
    const std::string* id = row.FindString("id");
    const std::string* name = row.FindString("name");
    const base::Value* last_seen = row.Find("lastSeen");
    if (!id || !name || !IsLabel(*id) || !IsLabel(*name) || !last_seen ||
        !crew_ids.insert(*id).second) {
      return std::nullopt;
    }
    CrewMember member;
    member.id = *id;
    member.name = *name;
    if (last_seen->is_none()) {
      member.last_seen = std::nullopt;
    } else if (std::optional<double> seen = last_seen->GetIfDouble()) {
      if (!std::isfinite(*seen) || *seen < 0 || *seen > 8.64e15) {
        return std::nullopt;
      }
      member.last_seen = *seen;
    } else {
      return std::nullopt;
    }
    if (const base::Value* online = row.Find("online")) {
      if (!online->is_none() && !online->is_bool()) {
        return std::nullopt;
      }
      member.online = online->is_bool() && online->GetBool();
    }
    projection.crew.push_back(std::move(member));
  }
  return projection;
}

bool IsStartupSurface(const StartupDocument& document, bool allow_dev) {
  if (document.profile_key == 0 || document.off_the_record ||
      !document.primary_main_frame) {
    return false;
  }
  return chrome::IsMagicanStartupUrl(DocumentUrl(document), allow_dev);
}

bool IsFeedFirstDocument(const StartupDocument& document, bool allow_dev) {
  if (document.profile_key == 0 || document.off_the_record ||
      !document.primary_main_frame) {
    return false;
  }
  return chrome::IsMagicanFeedFirstUrl(DocumentUrl(document), allow_dev);
}

FeedReadKind ClassifyFeedRead(const StartupDocument& document, bool allow_dev) {
  if (IsFeedFirstDocument(document, allow_dev)) {
    return FeedReadKind::kSession;
  }
  if (IsStartupSurface(document, allow_dev)) {
    return FeedReadKind::kReservation;
  }
  return FeedReadKind::kDenied;
}

std::string LoomReservationJson(bool reserved, bool native_composer) {
  base::DictValue root;
  root.Set("nativeLeftLoom", reserved);
  if (native_composer) {
    root.Set("nativeComposer", true);
  }
  return base::WriteJson(root).value_or(std::string());
}

namespace {

bool IsLowerHex(std::string_view value, size_t exact) {
  if (value.size() != exact) {
    return false;
  }
  for (const char c : value) {
    if ((c < '0' || c > '9') && (c < 'a' || c > 'f')) {
      return false;
    }
  }
  return true;
}

bool IsToken(std::string_view value) {
  if (value.empty() || value.size() > 128) {
    return false;
  }
  for (const char c : value) {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                    (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
    if (!ok) {
      return false;
    }
  }
  return true;
}

std::optional<std::string> OneString(const base::DictValue& dict,
                                     const char* name) {
  if (!name) {
    return std::nullopt;
  }
  const std::string* value = dict.FindString(name);
  if (!value) {
    return std::nullopt;
  }
  return *value;
}

bool AgreedString(const base::DictValue& dict,
                  const char* camel,
                  const char* snake,
                  std::string* out) {
  const std::optional<std::string> left = OneString(dict, camel);
  const std::optional<std::string> right = OneString(dict, snake);
  if (left && right && *left != *right) {
    return false;
  }
  if (!left && !right) {
    return false;
  }
  *out = left ? *left : *right;
  return true;
}

std::optional<uint64_t> AsU64(const base::Value* value) {
  if (!value) {
    return std::nullopt;
  }
  if (value->is_int()) {
    const int number = value->GetInt();
    if (number < 0) {
      return std::nullopt;
    }
    return static_cast<uint64_t>(number);
  }
  if (!value->is_double()) {
    return std::nullopt;
  }
  const double number = value->GetDouble();
  if (!std::isfinite(number) || number < 0 || std::floor(number) != number ||
      number > static_cast<double>(std::numeric_limits<uint64_t>::max())) {
    return std::nullopt;
  }
  return static_cast<uint64_t>(number);
}

bool AgreedU64(const base::DictValue& dict,
               const char* camel,
               const char* snake,
               uint64_t* out) {
  const base::Value* left = camel ? dict.Find(camel) : nullptr;
  const base::Value* right = snake ? dict.Find(snake) : nullptr;
  const std::optional<uint64_t> left_n = AsU64(left);
  const std::optional<uint64_t> right_n = AsU64(right);
  if (left && !left_n) {
    return false;
  }
  if (right && !right_n) {
    return false;
  }
  if (left_n && right_n && *left_n != *right_n) {
    return false;
  }
  if (!left_n && !right_n) {
    return false;
  }
  *out = left_n ? *left_n : *right_n;
  return true;
}

GrantBody Malformed() { return GrantBody(); }

GrantBody ParseEnvelopeDict(const base::DictValue& dict) {
  GrantEnvelope envelope;
  if (!AgreedString(dict, nullptr, "digest", &envelope.digest) ||
      !IsLowerHex(envelope.digest, 64) ||
      !AgreedString(dict, "profileNonce", "profile_nonce",
                    &envelope.profile_nonce) ||
      !AgreedString(dict, "processNonce", "process_nonce",
                    &envelope.process_nonce) ||
      !AgreedString(dict, "bootId", "boot_id", &envelope.boot_id) ||
      !IsToken(envelope.boot_id) ||
      !AgreedString(dict, "installId", "installation_id",
                    &envelope.installation_id) ||
      !IsToken(envelope.installation_id) ||
      !AgreedString(dict, "sessionGeneration", "engine_session_generation",
                    &envelope.engine_session_generation) ||
      !IsToken(envelope.engine_session_generation) ||
      !AgreedString(dict, "keyId", "key_id", &envelope.key_id) ||
      !IsToken(envelope.key_id) ||
      !AgreedString(dict, "engineKeyId", "engine_key_id",
                    &envelope.engine_key_id) ||
      !IsLowerHex(envelope.engine_key_id, 64) ||
      !AgreedString(dict, "projectionJson", "projection_json",
                    &envelope.projection_json) ||
      envelope.projection_json.size() > kMaxProjectionBytes ||
      !AgreedString(dict, nullptr, "mac", &envelope.mac) ||
      !IsLowerHex(envelope.mac, 64)) {
    return Malformed();
  }
  uint64_t epoch = 0;
  uint64_t expiry = 0;
  uint64_t schema = 0;
  if (!AgreedU64(dict, "browserEpoch", "epoch", &epoch) ||
      !AgreedU64(dict, "expiresAtUnix", "expiry", &expiry) ||
      !AgreedU64(dict, nullptr, "schema", &schema) ||
      schema > static_cast<uint64_t>(std::numeric_limits<int>::max())) {
    return Malformed();
  }
  envelope.epoch = epoch;
  envelope.schema = static_cast<int>(schema);
  envelope.expiry =
      base::Time::UnixEpoch() + base::Seconds(static_cast<int64_t>(expiry));
  std::string principal;
  std::string workspace;
  if (const base::DictValue* scope = dict.FindDict("scope")) {
    const std::string* scope_principal = scope->FindString("principal");
    const std::string* scope_workspace = scope->FindString("workspace");
    if (!scope_principal || !scope_workspace) {
      return Malformed();
    }
    principal = *scope_principal;
    workspace = *scope_workspace;
  }
  if (const std::string* top = dict.FindString("principal")) {
    if (!principal.empty() && *top != principal) {
      return Malformed();
    }
    principal = *top;
  }
  if (const std::string* top = dict.FindString("workspace")) {
    if (!workspace.empty() && *top != workspace) {
      return Malformed();
    }
    workspace = *top;
  }
  envelope.scope = Scope{principal, workspace};
  if (!IsValidScope(envelope.scope)) {
    return Malformed();
  }
  GrantBody body;
  body.kind = GrantBodyKind::kGrant;
  body.envelope = std::move(envelope);
  return body;
}

bool IsNonce(std::string_view value) {
  return value.size() >= 16 && IsToken(value);
}

bool ClaimOrigin(std::string_view origin, bool allow_dev) {
  if (origin.find('@') != std::string_view::npos) {
    return false;
  }
  if (origin == chrome::kPackagedMagicanUiOrigin) {
    return true;
  }
  return allow_dev &&
         chrome::IsDevLoopbackMagicanUrl(GURL(std::string(origin)));
}

std::optional<std::string> ClaimPath(std::string_view path) {
  if (path.find('\\') != std::string_view::npos ||
      path.find("..") != std::string_view::npos) {
    return std::nullopt;
  }
  if (path.size() > 1 && path.back() == '/') {
    path.remove_suffix(1);
  }
  if (path == "/home" || path == "/feed" || path == "/drops") {
    return std::string(path);
  }
  return std::nullopt;
}

}  // namespace

GrantBody ParseGrantBody(std::string_view json) {
  std::optional<base::DictValue> root =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!root) {
    return Malformed();
  }
  if (const base::Value* grant = root->Find("grant")) {
    if (grant->is_none()) {
      GrantBody withheld;
      withheld.kind = GrantBodyKind::kWithheld;
      return withheld;
    }
    if (!grant->is_dict()) {
      return Malformed();
    }
    return ParseEnvelopeDict(grant->GetDict());
  }
  return ParseEnvelopeDict(*root);
}

std::string GrantRequestBody(uint64_t epoch,
                             std::string_view profile_nonce,
                             std::string_view process_nonce,
                             std::string_view key_id,
                             bool retire_authority,
                             std::optional<int64_t> retired_navigation_id) {
  base::DictValue body;
  if (epoch <= static_cast<uint64_t>(std::numeric_limits<int>::max())) {
    body.Set("browserEpoch", static_cast<int>(epoch));
  } else {
    body.Set("browserEpoch", static_cast<double>(epoch));
  }
  body.Set("profileNonce", std::string(profile_nonce));
  body.Set("processNonce", std::string(process_nonce));
  body.Set("keyId", std::string(key_id));
  if (retire_authority) {
    body.Set("retireAuthority", true);
  }
  if (retired_navigation_id && *retired_navigation_id > 0) {
    const int64_t id = *retired_navigation_id;
    if (id <= static_cast<int64_t>(std::numeric_limits<int>::max())) {
      body.Set("retiredNavigationId", static_cast<int>(id));
    } else {
      body.Set("retiredNavigationId", static_cast<double>(id));
    }
  }
  return base::WriteJson(body).value_or(std::string());
}

std::optional<DocumentClaim> MintDocumentClaim(
    const StartupDocument& document,
    bool allow_dev,
    std::string_view principal,
    std::string_view workspace,
    std::string_view process_nonce,
    std::string_view profile_nonce,
    std::string_view request_id,
    std::string_view operation,
    std::string_view intent_text) {
  const std::optional<std::string> path = ClaimPath(document.path);
  std::string_view query = document.query;
  while (!query.empty() && query.front() == '?') {
    query.remove_prefix(1);
  }
  if (document.profile_key == 0 || document.off_the_record ||
      !document.primary_main_frame || !path ||
      document.navigation_id <= 0 || !ClaimOrigin(document.origin, allow_dev) ||
      chrome::MagicanQueryBlocksFeedFirst(query) || !IsNonce(process_nonce) ||
      !IsNonce(profile_nonce) || !IsToken(request_id) ||
      (operation != "do" && operation != "teach" && operation != "drop" &&
       operation != "connect") ||
      !IsValidScope(Scope{std::string(principal), std::string(workspace)})) {
    return std::nullopt;
  }
  DocumentClaim claim;
  claim.origin = document.origin;
  claim.path = *path;
  claim.query = std::string(query);
  claim.source = claim.origin + claim.path;
  if (!claim.query.empty()) {
    claim.source.push_back('?');
    claim.source.append(claim.query);
  }
  if (claim.source.size() > 512) {
    return std::nullopt;
  }
  claim.navigation_id = base::NumberToString(document.navigation_id);
  claim.process_nonce = std::string(process_nonce);
  claim.profile_nonce = std::string(profile_nonce);
  claim.principal = std::string(principal);
  claim.workspace = std::string(workspace);
  claim.request_id = std::string(request_id);
  claim.operation = std::string(operation);
  claim.intent_digest = DigestHex(intent_text);
  return claim;
}

std::string DocumentClaimJson(const DocumentClaim& claim) {
  base::DictValue body;
  body.Set("processNonce", claim.process_nonce);
  body.Set("profileNonce", claim.profile_nonce);
  body.Set("origin", claim.origin);
  body.Set("path", claim.path);
  if (!claim.query.empty()) {
    body.Set("query", claim.query);
  }
  body.Set("navigationId", claim.navigation_id);
  body.Set("principal", claim.principal);
  body.Set("workspace", claim.workspace);
  body.Set("requestId", claim.request_id);
  body.Set("operation", claim.operation);
  body.Set("intentDigest", claim.intent_digest);
  // CamelCase, same as the other claim fields. Snake case is an alias.
  // An empty lease is omitted, which the engine reads as empty.
  if (!claim.approval_proof.empty()) {
    body.Set("approvalProof", claim.approval_proof);
  }
  return base::WriteJson(body).value_or(std::string());
}

bool DocumentClaimMatches(const DocumentClaim& claim,
                          std::string_view operation,
                          std::string_view intent_text,
                          std::string_view source,
                          std::string_view request_id) {
  return claim.operation == operation && claim.source == source &&
         claim.request_id == request_id &&
         claim.intent_digest == DigestHex(intent_text);
}

}  // namespace magican::startup
