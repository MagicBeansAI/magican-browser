// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/startup_exchange.h"

#include <algorithm>
#include <utility>

#include "base/containers/span.h"
#include "base/strings/string_number_conversions.h"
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
#include "crypto/random.h"
#include "url/origin.h"

namespace magican::startup {
namespace {

constexpr char kCipherService[] = "ai.magicbeans.magican.feed-first-cipher.v1";
constexpr char kCipherAccount[] = "browser-grant-v1";
constexpr char kGrantPath[] = "/api/magician/v2/startup/snapshot";
constexpr char kDocumentPath[] = "/api/magician/v2/startup/document";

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

std::optional<credential::InboundHttp> PostLoopback(
    const GURL& engine,
    std::string_view path,
    std::string body,
    credential::SessionSource* source,
    credential::FetchTransport* transport) {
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
  credential::OutboundHttp request;
  request.method = "POST";
  request.url = url::Origin::Create(engine).Serialize() + std::string(path);
  request.has_body = true;
  request.body = std::move(body);
  request.headers.emplace_back("authorization", "Bearer " + *bearer);
  request.headers.emplace_back("content-type", "application/json");
  Wipe(&*bearer);
  auto response = transport->Send(request);
  if (!request.headers.empty()) {
    Wipe(&request.headers.front().second);
  }
  if (!response.has_value()) {
    return std::nullopt;
  }
  return std::move(*response);
}

void OnGrantBody(uintptr_t profile_key,
                 uint64_t observed,
                 std::string response) {
  const StartupSession::GrantConsumeResult result =
      GetStartupSession().CompleteOfflineGrant(profile_key, observed, response,
                                               base::Time::Now());
  GetStartupSession().FinishExchange(profile_key);
  if (result == StartupSession::GrantConsumeResult::kRetired) {
    StartOfflineGrantExchange(profile_key);
  }
}

std::string BlockingFetch(std::string request_json) {
  auto source = credential::CreateSessionSource();
  auto transport = credential::CreateDirectLoopbackFetchTransport();
  std::optional<std::string> body = FetchOfflineGrantBody(
      GURL(chrome::kMagicianEngineOrigin), std::move(request_json),
      source.get(), transport.get());
  return body.value_or(std::string());
}

void ContinueAfterKey(uintptr_t profile_key, PlatformKeyMaterial material) {
  if (!material.ok) {
    GetStartupSession().FinishExchange(profile_key);
    return;
  }
  GetProcessSealingCipher().Install(material.kind, std::move(material.key_id),
                                    std::move(material.key));
  const StartupSession::OfflineGrantAttempt attempt =
      GetStartupSession().PrepareOfflineGrantAttempt(profile_key);
  if (!attempt.ready) {
    GetStartupSession().FinishExchange(profile_key);
    return;
  }
  const uint64_t observed = attempt.observed_publish_generation;
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      base::BindOnce(&BlockingFetch, std::move(attempt.body)),
      base::BindOnce(&OnGrantBody, profile_key, observed));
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

std::optional<std::string> FetchOfflineGrantBody(
    const GURL& engine,
    std::string request_json,
    credential::SessionSource* source,
    credential::FetchTransport* transport) {
  std::optional<credential::InboundHttp> response = PostLoopback(
      engine, kGrantPath, std::move(request_json), source, transport);
  if (!response || response->status < 200 || response->status >= 300) {
    return std::nullopt;
  }
  return std::move(response->body);
}

std::optional<int> PostDocumentClaim(const GURL& engine,
                                     std::string claim_json,
                                     credential::SessionSource* source,
                                     credential::FetchTransport* transport) {
  std::optional<credential::InboundHttp> response = PostLoopback(
      engine, kDocumentPath, std::move(claim_json), source, transport);
  if (!response) {
    return std::nullopt;
  }
  return response->status;
}

void StartOfflineGrantExchange(uintptr_t profile_key) {
  // Refuses while offline grants are off, before any key load or POST.
  if (!GetStartupSession().TryStartExchange(profile_key)) {
    return;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      base::BindOnce([] {
        KeychainPlatformKeyStore store;
        return LoadOrCreatePlatformKey(&store);
      }),
      base::BindOnce(&ContinueAfterKey, profile_key));
}

}  // namespace magican::startup
