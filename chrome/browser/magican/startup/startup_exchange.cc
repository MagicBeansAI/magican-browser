// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/startup_exchange.h"

#include <algorithm>
#include <utility>

#include "base/containers/span.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/synchronization/lock.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/common/magican_feed_first_url.h"
#include "chrome/common/magican_ui_origin.h"
#include "crypto/aead.h"
#include "crypto/hash.h"
#include "crypto/random.h"
#include "url/origin.h"

namespace magican::startup {
namespace {

// The credential layer stores only allow-listed services.
constexpr const char* kCipherService = credential::kFeedFirstCipherService;
constexpr char kCipherAccount[] = "browser-grant-v1";
constexpr char kGrantPath[] = "/api/magician/v2/startup/snapshot";
constexpr char kDocumentPath[] = "/api/magician/v2/startup/document";
constexpr char kFeedFirstHeader[] = "x-magican-feed-first";
constexpr char kFeedFirstValue[] = "3";

KeyKind PlatformKind() {
#if BUILDFLAG(IS_MAC)
  return KeyKind::kKeychain;
#elif BUILDFLAG(IS_LINUX)
  return KeyKind::kSecretService;
#else
  return KeyKind::kMissing;
#endif
}

void Wipe(std::string* value) {
  if (value) {
    std::ranges::fill(*value, '\0');
  }
}

class KeychainPlatformKeyStore : public PlatformKeyStore {
 public:
  KeyReadResult Read() override {
    KeyReadResult result;
    auto stored =
        credential::CopyStoredSecret(kCipherService, kCipherAccount, false);
    if (!stored.has_value()) {
      result.kind = KeyReadKind::kError;
      return result;
    }
    if (!stored->has_value()) {
      result.kind = KeyReadKind::kMissing;
      return result;
    }
    result.kind = KeyReadKind::kValue;
    result.value = std::move(**stored);
    return result;
  }

  bool Write(std::string_view hex_key) override {
    return credential::StoreSecret(kCipherService, kCipherAccount, hex_key,
                                   false);
  }
};

std::optional<std::string> ReadBearer(const credential::ApiOrigin& origin,
                                      credential::SessionSource* source) {
  const std::string account = credential::EngineKeychainAccount(origin);
  if (account.empty() || !source) {
    return std::nullopt;
  }
  auto blob = source->Read(credential::kEngineSessionService, account);
  if (!blob.has_value() || !blob->has_value() || blob->value().empty()) {
    return std::nullopt;
  }
  auto bearer = credential::DecodeEngineSession(origin, blob->value());
  Wipe(&blob->value());
  if (!bearer.has_value() || !bearer->has_value() || bearer->value().empty()) {
    return std::nullopt;
  }
  return std::move(bearer->value());
}

std::optional<LoopbackResult> PostLoopback(
    const GURL& engine,
    std::string_view path,
    std::string body,
    credential::SessionSource* source,
    credential::FetchTransport* transport,
    bool feed_first_header) {
  if (!chrome::IsDevLoopbackMagicanUrl(engine) || !source || !transport) {
    return std::nullopt;
  }
  const std::optional<credential::ApiOrigin> origin =
      credential::ParseApiOrigin(engine.spec());
  if (!origin) {
    return std::nullopt;
  }
  std::optional<std::string> bearer = ReadBearer(*origin, source);
  if (!bearer || body.find(*bearer) != std::string::npos) {
    Wipe(bearer ? &*bearer : nullptr);
    return std::nullopt;
  }
  LoopbackResult result;
  result.bearer_tag = crypto::hash::Sha256(std::string_view(*bearer));
  credential::OutboundHttp request;
  request.method = "POST";
  request.url = url::Origin::Create(engine).Serialize() + std::string(path);
  request.has_body = true;
  request.body = std::move(body);
  // Authorization stays first. The wipe below clears only that value.
  request.headers.emplace_back("authorization", "Bearer " + *bearer);
  request.headers.emplace_back("content-type", "application/json");
  if (feed_first_header) {
    request.headers.emplace_back(kFeedFirstHeader, kFeedFirstValue);
  }
  Wipe(&*bearer);
  auto response = transport->Send(request);
  if (!request.headers.empty()) {
    Wipe(&request.headers.front().second);
  }
  if (!response.has_value()) {
    return result;
  }
  result.status = response->status;
  result.body = std::move(response->body);
  return result;
}

void OnGrantBody(uintptr_t profile_key,
                 uint64_t attempt_id,
                 uint64_t observed,
                 std::optional<LoopbackResult> result) {
  if (!result) {
    GetStartupSession().FinishExchangeAttempt(profile_key, attempt_id);
    return;
  }
  const StartupSession::GrantFetchEffect effect =
      GetStartupSession().CompleteGrantFetch(
          profile_key, attempt_id, observed, result->status,
          std::move(result->body), result->bearer_tag, base::Time::Now());
  if (effect == StartupSession::GrantFetchEffect::kStartCold) {
    StartOfflineGrantExchange(profile_key);
  }
}

std::optional<LoopbackResult> BlockingFetch(std::string request_json,
                                            bool feed_first_header) {
  auto source = credential::CreateSessionSource();
  auto transport = credential::CreateDirectLoopbackFetchTransport();
  return FetchOfflineGrantBody(GURL(chrome::kMagicianEngineOrigin),
                               std::move(request_json), source.get(),
                               transport.get(), feed_first_header);
}

void ContinueAfterKey(uintptr_t profile_key,
                      uint64_t attempt_id,
                      PlatformKeyMaterial material) {
  if (GetStartupSession().exchange_attempt_id(profile_key) != attempt_id) {
    return;
  }
  if (!material.ok) {
    GetStartupSession().FinishExchangeAttempt(profile_key, attempt_id);
    return;
  }
  GetProcessSealingCipher().Install(material.kind, std::move(material.key_id),
                                    std::move(material.key));
  if (GetStartupSession().exchange_attempt_id(profile_key) != attempt_id) {
    return;
  }
  StartupSession::OfflineGrantAttempt attempt =
      GetStartupSession().PrepareOfflineGrantAttempt(profile_key);
  if (!attempt.ready) {
    GetStartupSession().FinishExchangeAttempt(profile_key, attempt_id);
    return;
  }
  const uint64_t observed = attempt.observed_publish_generation;
  const bool feed_first_header =
      GetStartupSession().offline_grants_enabled();
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      base::BindOnce(&BlockingFetch, std::move(attempt.body),
                     feed_first_header),
      base::BindOnce(&OnGrantBody, profile_key, attempt_id, observed));
}

void OnRetireBody(uintptr_t profile_key,
                  uint64_t retire_post_id,
                  std::optional<LoopbackResult> result) {
  std::optional<int> status;
  if (result) {
    status = result->status;
  }
  GetStartupSession().CompleteRetireFetch(profile_key, retire_post_id, status);
}

}  // namespace

PlatformKeyMaterial LoadOrCreatePlatformKey(PlatformKeyStore* store) {
  PlatformKeyMaterial material;
  const KeyKind kind = PlatformKind();
  if (!store || !KeyQualifies(kind)) {
    return material;
  }
  const KeyReadResult read = store->Read();
  std::string hex;
  if (read.kind == KeyReadKind::kError) {
    return material;
  }
  if (read.kind == KeyReadKind::kValue) {
    hex = read.value;
  } else {
    const std::vector<uint8_t> created = crypto::RandBytesAsVector(
        crypto::aead::KeySizeFor(crypto::aead::AES_256_GCM));
    hex = base::HexEncodeLower(created);
    if (!store->Write(hex)) {
      Wipe(&hex);
      return material;
    }
  }
  std::vector<uint8_t> key;
  if (!base::HexStringToBytes(hex, &key) ||
      key.size() != crypto::aead::KeySizeFor(crypto::aead::AES_256_GCM)) {
    Wipe(&hex);
    return material;
  }
  std::string labeled = "feed-first-browser-key-v1";
  labeled.append(reinterpret_cast<const char*>(key.data()), key.size());
  material.ok = true;
  material.kind = kind;
  material.key_id = DigestHex(labeled);
  material.key = std::move(key);
  Wipe(&hex);
  Wipe(&labeled);
  return material;
}

PlatformKeyMaterial LoadPlatformKeyBlocking() {
  static base::NoDestructor<base::Lock> lock;
  base::AutoLock guard(*lock);
  KeychainPlatformKeyStore store;
  return LoadOrCreatePlatformKey(&store);
}

std::optional<LoopbackResult> FetchOfflineGrantBody(
    const GURL& engine,
    std::string request_json,
    credential::SessionSource* source,
    credential::FetchTransport* transport,
    bool feed_first_header) {
  return PostLoopback(engine, kGrantPath, std::move(request_json), source,
                      transport, feed_first_header);
}

std::optional<int> PostDocumentClaim(const GURL& engine,
                                     std::string claim_json,
                                     credential::SessionSource* source,
                                     credential::FetchTransport* transport,
                                     bool feed_first_header) {
  std::optional<LoopbackResult> response = PostLoopback(
      engine, kDocumentPath, std::move(claim_json), source, transport,
      feed_first_header);
  if (!response || !response->status) {
    return std::nullopt;
  }
  return response->status;
}

std::optional<int> PostDocumentClaimBlocking(std::string claim_json,
                                             bool feed_first_header) {
  auto source = credential::CreateSessionSource();
  auto transport = credential::CreateDirectLoopbackFetchTransport();
  return PostDocumentClaim(GURL(chrome::kMagicianEngineOrigin),
                           std::move(claim_json), source.get(),
                           transport.get(), feed_first_header);
}

void StartOfflineGrantExchange(uintptr_t profile_key) {
  // Refuses while offline grants are off, before any key load or POST.
  if (!GetStartupSession().TryStartExchange(profile_key)) {
    return;
  }
  const uint64_t attempt_id =
      GetStartupSession().exchange_attempt_id(profile_key);
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      base::BindOnce(&LoadPlatformKeyBlocking),
      base::BindOnce(&ContinueAfterKey, profile_key, attempt_id));
}

void StartOfflineGrantRevalidate(uintptr_t profile_key,
                                 int64_t navigation_id) {
  StartupSession::ExchangeTicket ticket =
      GetStartupSession().BeginRevalidate(profile_key, navigation_id);
  if (!ticket.started) {
    return;
  }
  const uint64_t attempt_id = ticket.attempt_id;
  const uint64_t observed = ticket.observed_publish_generation;
  const bool feed_first_header =
      GetStartupSession().offline_grants_enabled();
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      base::BindOnce(&BlockingFetch, std::move(ticket.body),
                     feed_first_header),
      base::BindOnce(&OnGrantBody, profile_key, attempt_id, observed));
}

void DeliverPendingRetire(uintptr_t profile_key) {
  StartupSession::RetirePost post =
      GetStartupSession().BeginRetirePost(profile_key);
  if (!post.started) {
    return;
  }
  const uint64_t retire_post_id = post.retire_post_id;
  const bool feed_first_header =
      GetStartupSession().offline_grants_enabled();
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      base::BindOnce(&BlockingFetch, std::move(post.body),
                     feed_first_header),
      base::BindOnce(&OnRetireBody, profile_key, retire_post_id));
}

}  // namespace magican::startup
