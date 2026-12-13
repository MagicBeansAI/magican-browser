// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/startup_custody.h"

#include <algorithm>
#include <map>
#include <utility>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/common/magican_ui_origin.h"
#include "crypto/hash.h"
#include "crypto/secure_util.h"
#include "url/origin.h"

namespace magican::startup {
namespace {

// The credential layer stores only allow-listed services.
constexpr const char* kService = credential::kFeedFirstSessionService;
constexpr char kDirectory[] = "feed-first-session";
constexpr char kHeadFile[] = "activation.json";
constexpr size_t kHeadLimit = 1024;
constexpr size_t kSecretLimit = 2048;
constexpr std::string_view kDomain = "magican.feed-first.session.v1";
constexpr std::string_view kSeparator("\0", 1);

struct Head {
  GURL engine;
  base::Uuid record;
  bool active;
};

struct Coordinator {
  scoped_refptr<CustodyRevision> revision =
      base::MakeRefCounted<CustodyRevision>();
  scoped_refptr<base::SequencedTaskRunner> worker =
      // Custody work signs in and out over the loopback transport, which
      // waits on a WaitableEvent for each response.
      base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE,
           base::TaskShutdownBehavior::BLOCK_SHUTDOWN});
};

Coordinator& ForOwner(const CustodyOwner& owner) {
  static base::NoDestructor<std::map<base::FilePath, Coordinator>> owners;
  return owners->try_emplace(owner.path).first->second;
}

void Wipe(std::string& secret) {
  std::ranges::fill(secret, '\0');
}

std::string EngineBinding(const GURL& engine) {
  auto parsed = credential::ParseApiOrigin(engine.spec());
  if (!parsed || !chrome::IsValidMagicanUiOrigin(engine)) {
    return {};
  }
  return credential::CanonicalEngineOrigin(*parsed);
}

bool ValidBearer(std::string_view bearer) {
  return bearer.size() == 47 && bearer.starts_with("mag_") &&
         std::ranges::all_of(bearer.substr(4), [](char c) {
           return base::IsAsciiAlpha(c) || base::IsAsciiDigit(c) || c == '-' ||
                  c == '_';
         });
}

base::expected<std::optional<Head>, CustodyResult> ReadHead(
    const apps_owner::StateDirectory& dir) {
  auto data = dir.Read(kHeadFile, kHeadLimit);
  if (!data.has_value()) {
    return base::unexpected(CustodyResult::kFailed);
  }
  if (!*data) {
    return std::nullopt;
  }
  auto json = base::JSONReader::ReadDict(**data, base::JSON_PARSE_RFC);
  const auto* origin = json ? json->FindString("origin") : nullptr;
  const auto* record = json ? json->FindString("record") : nullptr;
  const auto active = json ? json->FindBool("active") : std::nullopt;
  if (!origin || !record || !active || json->size() != 3) {
    return base::unexpected(CustodyResult::kFailed);
  }
  Head head{GURL(*origin), base::Uuid::ParseLowercase(*record), *active};
  if (origin->empty() || EngineBinding(head.engine) != *origin ||
      !head.record.is_valid()) {
    return base::unexpected(CustodyResult::kFailed);
  }
  return std::optional(std::move(head));
}

bool WriteHead(const apps_owner::StateDirectory& dir, const Head& head) {
  const std::string origin = EngineBinding(head.engine);
  if (origin.empty() || !head.record.is_valid()) {
    return false;
  }
  const auto json =
      base::WriteJson(base::DictValue()
                          .Set("origin", origin)
                          .Set("record", head.record.AsLowercaseString())
                          .Set("active", head.active));
  return json && dir.Replace(kHeadFile, *json, kHeadLimit).has_value();
}

base::expected<CustodySession, CustodyResult> ReadItem(
    const CustodyOwner& owner,
    const Head& head) {
  const std::string account = CustodyAccount(owner, head.engine);
  if (account.empty()) {
    return base::unexpected(CustodyResult::kFailed);
  }
  auto blob = credential::CopyStoredSecret(kService, account, false);
  if (!blob.has_value()) {
    return base::unexpected(CustodyResult::kDenied);
  }
  if (!*blob) {
    return base::unexpected(CustodyResult::kMissing);
  }
  auto json = (**blob).size() <= kSecretLimit
                  ? base::JSONReader::ReadDict(**blob, base::JSON_PARSE_RFC)
                  : std::nullopt;
  Wipe(**blob);
  auto* token = json ? json->FindString("token") : nullptr;
  const auto* origin = json ? json->FindString("origin") : nullptr;
  const auto* profile = json ? json->FindString("profile") : nullptr;
  const auto* record = json ? json->FindString("record") : nullptr;
  const auto* expiry = json ? json->FindString("expiry") : nullptr;
  int64_t seconds = 0;
  if (!token || !ValidBearer(*token) || !origin ||
      *origin != EngineBinding(head.engine) || !profile ||
      *profile != owner.stable_id || !record ||
      *record != head.record.AsLowercaseString() || !expiry ||
      !base::StringToInt64(*expiry, &seconds) ||
      json->size() != 5) {
    if (token) {
      Wipe(*token);
    }
    return base::unexpected(CustodyResult::kFailed);
  }
  const auto expires_at = base::Time::UnixEpoch() + base::Seconds(seconds);
  if (expires_at <= base::Time::Now()) {
    Wipe(*token);
    return base::unexpected(CustodyResult::kExpired);
  }
  return CustodySession(head.engine, head.record, expires_at, std::move(*token));
}

bool DeleteItem(const CustodyOwner& owner, const Head& head) {
  const std::string account = CustodyAccount(owner, head.engine);
  return !account.empty() &&
         credential::DeleteSecret(kService, account, false, true);
}

std::optional<credential::InboundHttp> SendSessionRequest(
    const CustodySession& session,
    std::string_view method,
    std::string_view path,
    credential::FetchTransport& transport) {
  const std::string origin = EngineBinding(session.engine());
  if (origin.empty() || !ValidBearer(session.bearer())) {
    return std::nullopt;
  }
  credential::OutboundHttp request;
  request.method = method;
  request.url = base::StrCat({origin, "/api/magician/v2/auth/", path});
  request.headers.emplace_back("authorization",
                               base::StrCat({"Bearer ", session.bearer()}));
  auto reply = transport.Send(request);
  Wipe(request.headers.front().second);
  if (!reply || reply->status != 200) {
    return std::nullopt;
  }
  return std::move(*reply);
}

}  // namespace

CustodyOwner MakeCustodyOwner(const base::FilePath& profile_path) {
  return {profile_path, base::HexEncodeLower(
                            crypto::hash::Sha256(profile_path.AsUTF8Unsafe()))};
}

std::string CustodyAccount(const CustodyOwner& owner, const GURL& engine) {
  const std::string origin = EngineBinding(engine);
  if (origin.empty() || !owner.path.IsAbsolute() ||
      owner.stable_id != MakeCustodyOwner(owner.path).stable_id) {
    return {};
  }
  return credential::Blake3DocumentHex(
      base::StrCat({kDomain, kSeparator, owner.stable_id, kSeparator, origin}));
}

bool CustodyTicket::current() const {
  return revision && revision->data.load() == observed &&
         (!document || document->data.load());
}

CustodyTicket BeginCustodyChange(const CustodyOwner& owner) {
  auto revision = ForOwner(owner).revision;
  const uint64_t next = revision->data.fetch_add(1u) + 1u;
  return {std::move(revision), next, nullptr};
}

CustodyTicket ObserveCustody(const CustodyOwner& owner) {
  auto revision = ForOwner(owner).revision;
  const uint64_t current = revision->data.load();
  return {std::move(revision), current, nullptr};
}

scoped_refptr<base::SequencedTaskRunner> CustodyTaskRunner(
    const CustodyOwner& owner) {
  return ForOwner(owner).worker;
}

CustodySession::CustodySession(GURL engine,
                               base::Uuid record,
                               base::Time expiry,
                               std::string bearer)
    : engine_(std::move(engine)),
      record_(record),
      expiry_(expiry),
      bearer_(std::move(bearer)) {
  Wipe(bearer);
}

CustodySession::CustodySession(CustodySession&& other) noexcept
    : CustodySession(std::move(other.engine_),
                     other.record_,
                     other.expiry_,
                     std::move(other.bearer_)) {
  Wipe(other.bearer_);
}

CustodySession::~CustodySession() {
  Wipe(bearer_);
}

std::optional<CustodySession> ParseCustodyLogin(const GURL& engine,
                                                std::string_view body,
                                                Scope* scope) {
  if (!scope || EngineBinding(engine).empty() || body.size() > 8 * 1024) {
    return std::nullopt;
  }
  auto json = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  auto* token = json ? json->FindString("token") : nullptr;
  const auto* type = json ? json->FindString("token_type") : nullptr;
  const auto* expires = json ? json->FindString("expires_at") : nullptr;
  const auto* principal = json ? json->FindString("principal") : nullptr;
  const auto* workspace = json ? json->FindString("workspace") : nullptr;
  base::Time expiry;
  if (!token || !ValidBearer(*token) || !type || *type != "Bearer" ||
      !expires || !base::Time::FromUTCString(expires->c_str(), &expiry) ||
      expiry <= base::Time::Now() || !principal || !workspace ||
      !IsValidScope(Scope{*principal, *workspace})) {
    if (token) {
      Wipe(*token);
    }
    return std::nullopt;
  }
  *scope = {*principal, *workspace};
  return CustodySession(engine, base::Uuid::GenerateRandomV4(), expiry,
                        std::move(*token));
}

std::optional<Scope> VerifyCustodySession(
    const CustodySession& session,
    credential::FetchTransport& transport) {
  if (session.expiry() <= base::Time::Now()) {
    return std::nullopt;
  }
  const auto reply = SendSessionRequest(session, "GET", "session", transport);
  const auto json =
      reply ? base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC)
            : std::nullopt;
  const auto* principal = json ? json->FindString("principal") : nullptr;
  const auto* workspace = json ? json->FindString("workspace") : nullptr;
  if (!principal || !workspace) {
    return std::nullopt;
  }
  Scope scope{*principal, *workspace};
  return IsValidScope(scope) ? std::optional(std::move(scope)) : std::nullopt;
}

void LogoutCustodySession(const CustodySession& session,
                          credential::FetchTransport& transport) {
  SendSessionRequest(session, "POST", "logout", transport);
}

CustodyResult ActivateCustody(const CustodyOwner& owner,
                              const CustodyTicket& ticket,
                              const CustodySession& session,
                              uint64_t route_revision) {
  auto still_current = [&] {
    const auto route = edge::ReadSelectedSettingsEngineRoute();
    return ticket.current() && route && route->revision == route_revision &&
           url::Origin::Create(session.engine()).IsSameOriginWith(route->url);
  };
  if (!still_current()) {
    return CustodyResult::kStale;
  }
  auto profile = apps_owner::StateDirectory::OpenAppData(owner.path);
  auto dir = profile ? profile->OpenPrivateChild(kDirectory, true)
                     : base::unexpected(profile.error());
  const std::string account = CustodyAccount(owner, session.engine());
  if (!dir || account.empty()) {
    return CustodyResult::kFailed;
  }
  Head head{session.engine(), session.record(), false};
  if (!WriteHead(*dir, head)) {
    return CustodyResult::kFailed;
  }
  base::DictValue item;
  item.Set("origin", EngineBinding(session.engine()));
  item.Set("profile", owner.stable_id);
  item.Set("record", session.record().AsLowercaseString());
  item.Set("expiry",
           base::NumberToString(
               session.expiry().InMillisecondsSinceUnixEpoch() / 1000));
  item.Set("token", session.bearer());
  auto encoded = base::WriteJson(item);
  Wipe(*item.FindString("token"));
  if (!encoded) {
    return CustodyResult::kFailed;
  }
  const bool stored =
      credential::StoreSecret(kService, account, *encoded, true);
  Wipe(*encoded);
  if (!stored) {
    return CustodyResult::kDenied;
  }
  head.active = true;
  if (still_current() && WriteHead(*dir, head) && still_current()) {
    return CustodyResult::kReady;
  }
  // A failure after rename can leave the new head visible. Removing its
  // matching item closes admission even if the recovery write also fails.
  head.active = false;
  WriteHead(*dir, head);
  DeleteItem(owner, head);
  return CustodyResult::kFailed;
}

base::expected<CustodySession, CustodyResult> ReadCustody(
    const CustodyOwner& owner,
    const GURL& engine) {
  auto profile = apps_owner::StateDirectory::OpenAppData(owner.path);
  if (!profile) {
    return base::unexpected(CustodyResult::kFailed);
  }
  auto dir = profile->OpenPrivateChild(kDirectory);
  if (!dir) {
    return base::unexpected(CustodyResult::kMissing);
  }
  auto head = ReadHead(*dir);
  if (!head.has_value()) {
    return base::unexpected(head.error());
  }
  if (!*head) {
    return base::unexpected(CustodyResult::kMissing);
  }
  if (!(**head).active ||
      !url::Origin::Create((**head).engine).IsSameOriginWith(engine)) {
    return base::unexpected(CustodyResult::kRetired);
  }
  return ReadItem(owner, **head);
}

void DiscardCustodyRecord(const CustodyOwner& owner, const base::Uuid& record) {
  auto profile = apps_owner::StateDirectory::OpenAppData(owner.path);
  if (!profile) {
    return;
  }
  auto dir = profile->OpenPrivateChild(kDirectory);
  if (!dir) {
    return;
  }
  auto head = ReadHead(*dir);
  if (!head.has_value() || !*head || (**head).record != record) {
    return;
  }
  (**head).active = false;
  WriteHead(*dir, **head);
  DeleteItem(owner, **head);
}

CustodyRetirement RetireCustody(const CustodyOwner& owner,
                                const CustodyTicket& ticket,
                                const std::optional<BearerTag>& expected) {
  // Unconditional retirement was queued on the profile sequence before
  // any newer activation. Its tombstone must survive a failed newer login.
  // A conditional notification still has to match the current item.
  if (expected && !ticket.current()) {
    return {.result = CustodyResult::kStale};
  }
  auto profile = apps_owner::StateDirectory::OpenAppData(owner.path);
  if (!profile) {
    return {.result = CustodyResult::kFailed};
  }
  // Create/verify the private directory even when there is no item. A
  // malformed or inaccessible directory is a failed local clear.
  auto dir = profile->OpenPrivateChild(kDirectory, true);
  if (!dir) {
    return {.result = CustodyResult::kFailed};
  }
  auto head = ReadHead(*dir);
  if (!head.has_value()) {
    return {.result = head.error()};
  }
  if (!*head || (expected && !(**head).active)) {
    return {.result = ticket.current() ? CustodyResult::kRetired
                                       : CustodyResult::kStale};
  }
  auto previous = ReadItem(owner, **head);
  uint64_t fenced_revision = ticket.observed;
  if (expected) {
    if (!previous) {
      return {.result = previous.error()};
    }
    const auto tag = crypto::hash::Sha256(previous->bearer());
    if (!crypto::SecureMemEqual(base::as_byte_span(tag),
                                base::as_byte_span(*expected)) ||
        !ticket.revision->data.compare_exchange_strong(fenced_revision,
                                                       fenced_revision + 1)) {
      return {.result = CustodyResult::kStale};
    }
    ++fenced_revision;
  }
  (**head).active = false;
  if (expected && ticket.revision->data.load() != fenced_revision) {
    return {.result = CustodyResult::kStale};
  }
  if (!WriteHead(*dir, **head)) {
    return {.result = CustodyResult::kFailed,
            .fenced_revision = fenced_revision};
  }
  if (!DeleteItem(owner, **head)) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(&DiscardCustodyRecord, owner, (**head).record),
        base::Seconds(2));
  }
  if (!previous) {
    return {.result = CustodyResult::kRetired,
            .fenced_revision = fenced_revision};
  }
  return {.result = CustodyResult::kRetired,
          .fenced_revision = fenced_revision,
          .previous = std::move(*previous)};
}

}  // namespace magican::startup
