// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// The Edge credential provider over this platform's store
// (credential_platform.h): the macOS login keychain or, on Linux, the
// Secret Service. Moved from credential_edge_mac.mm in P7-linux L4.

#include "chrome/browser/magican/credential/credential_edge.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/credential/credential_policy.h"

namespace magican::credential {
namespace {

// The Linux Secret Service waits on WaitableEvents for its bus sequence and
// prompts (P7-linux L4); the macOS keychain calls only block.
constexpr base::TaskTraits kStoreTraits = {base::MayBlock(),
                                           base::WithBaseSyncPrimitives()};

void Wipe(std::string* value) {
  if (!value) {
    return;
  }
  std::ranges::fill(base::span(*value), '\0');
  value->clear();
}

std::optional<ApiOrigin> ParsedOrigin(const GURL& origin) {
  if (!origin.is_valid()) {
    return std::nullopt;
  }
  return ParseApiOrigin(origin.spec());
}

std::optional<std::string> ReadLegacyEdgeProfileBlocking(GURL origin,
                                                         bool allow_ui) {
  const std::optional<ApiOrigin> parsed = ParsedOrigin(origin);
  if (!parsed) {
    return std::nullopt;
  }
  const std::string account = EdgeKeychainAccount(*parsed);
  if (account.empty()) {
    return std::nullopt;
  }
  base::expected<std::optional<std::string>, std::string> blob =
      CopyStoredSecret(kEdgeService, account, allow_ui);
  if (!blob.has_value() || !blob->has_value()) {
    return std::nullopt;
  }
  std::string raw = std::move(**blob);
  std::optional<std::string> accepted = AcceptedEdgeProfile(origin, raw);
  Wipe(&raw);
  return accepted;
}

std::optional<std::string> ReadEdgeProfileBlocking(GURL origin, bool allow_ui) {
  auto legacy = ReadLegacyEdgeProfileBlocking(origin, allow_ui);
  if (!legacy || !origin.SchemeIs("https")) {
    return legacy;
  }
  auto storage = SplitEdgeProfileForStorage(origin, *legacy);
  if (!storage) {
    Wipe(&*legacy);
    return std::nullopt;
  }
  Wipe(&storage->legacy_json);
  auto gateway = CopyStoredSecret(kEdgeGatewayService,
                                  storage->gateway_account, allow_ui);
  if (!gateway.has_value()) {
    Wipe(&*legacy);
    return std::nullopt;
  }
  if (!*gateway) {
    return legacy;
  }
  auto runtime = ComposeEdgeProfileForTransport(origin, *legacy, **gateway);
  Wipe(&**gateway);
  Wipe(&*legacy);
  return runtime;
}

// Quiet read of an exact Workspace item. The legacy origin item is a
// migration fallback only when its authenticated embedded scope is identical.
std::optional<std::string> ReadWorkspaceProfileBlocking(
    GURL origin, std::string principal, std::string workspace) {
  const auto parsed = ParsedOrigin(origin);
  if (!parsed)
    return std::nullopt;
  const auto account = EdgeWorkspaceKeychainAccount(*parsed, principal, workspace);
  if (account.empty())
    return std::nullopt;
  auto stored = CopyStoredSecret(kEdgeService, account, false);
  if (!stored.has_value())
    return std::nullopt;
  std::optional<std::string> legacy;
  if (stored->has_value()) {
    auto raw = std::move(**stored);
    legacy = AcceptedEdgeProfile(origin, raw);
    Wipe(&raw);
  } else {
    legacy = ReadLegacyEdgeProfileBlocking(origin, false);
  }
  const auto scope = legacy ? EdgeProfileScope(origin, *legacy) : std::nullopt;
  if (!scope || scope->first != principal || scope->second != workspace) {
    if (legacy)
      Wipe(&*legacy);
    return std::nullopt;
  }
  if (!origin.SchemeIs("https"))
    return legacy;
  auto split = SplitEdgeProfileForStorage(origin, *legacy);
  if (!split) {
    Wipe(&*legacy);
    return std::nullopt;
  }
  Wipe(&split->legacy_json);
  auto gateway = CopyStoredSecret(kEdgeGatewayService, split->gateway_account, false);
  if (!gateway.has_value()) {
    Wipe(&*legacy);
    return std::nullopt;
  }
  if (!*gateway)
    return legacy;
  auto result = ComposeEdgeProfileForTransport(origin, *legacy, **gateway);
  Wipe(&**gateway);
  Wipe(&*legacy);
  return result;
}

std::optional<std::string> ReadEngineBearerBlocking(GURL origin) {
  const std::optional<ApiOrigin> parsed = ParsedOrigin(origin);
  if (!parsed) {
    return std::nullopt;
  }
  const std::string account = EngineKeychainAccount(*parsed);
  if (!IsKeychainAccount(account)) {
    return std::nullopt;
  }
  base::expected<std::optional<std::string>, std::string> blob =
      CopyStoredSecret(kEngineSessionService, account, false);
  if (!blob.has_value() || !blob->has_value()) {
    return std::nullopt;
  }
  std::string raw = std::move(**blob);
  base::expected<std::optional<std::string>, std::string> token =
      DecodeEngineSession(*parsed, raw);
  Wipe(&raw);
  if (!token.has_value() || !token->has_value()) {
    return std::nullopt;
  }
  return std::move(**token);
}

bool StoreEdgeProfileBlocking(GURL origin, std::string profile_json,
                              bool publish_legacy) {
  const std::optional<ApiOrigin> parsed = ParsedOrigin(origin);
  const auto scope = parsed ? EdgeProfileScope(origin, profile_json) : std::nullopt;
  auto storage =
      parsed ? SplitEdgeProfileForStorage(origin, profile_json) : std::nullopt;
  Wipe(&profile_json);
  if (!storage) {
    return false;
  }
  const std::string account = EdgeKeychainAccount(*parsed);
  const std::string scoped_account = scope
      ? EdgeWorkspaceKeychainAccount(*parsed, scope->first, scope->second)
      : std::string();
  if (account.empty() || scoped_account.empty()) {
    Wipe(&storage->legacy_json);
    if (storage->gateway_json) {
      Wipe(&*storage->gateway_json);
    }
    return false;
  }

  bool stored_gateway = true;
  if (storage->gateway_json) {
    stored_gateway =
        StoreSecret(kEdgeGatewayService, storage->gateway_account,
                    *storage->gateway_json, true);
    Wipe(&*storage->gateway_json);
  }
  // Publish the rollback-compatible pairing only after its sidecar is ready.
  // A sidecar left by a retry or interruption requires the exact paired bearer.
  // Preserve the exact Workspace credential independently before updating
  // Desktop's origin-keyed compatibility item.
  const bool stored = stored_gateway &&
      StoreSecret(kEdgeService, scoped_account, storage->legacy_json, true) &&
      (!publish_legacy || StoreSecret(kEdgeService, account, storage->legacy_json, true));
  Wipe(&storage->legacy_json);
  return stored;
}

bool DeleteEdgeProfileBlocking(GURL origin, std::string device_id) {
  const auto parsed = ParsedOrigin(origin);
  if (!parsed) {
    return false;
  }
  const std::string account = EdgeKeychainAccount(*parsed);
  auto stored = ReadLegacyEdgeProfileBlocking(origin, false);
  if (!stored) {
    return false;
  }
  const auto device = EdgeProfileDeviceId(origin, *stored);
  const auto scope = EdgeProfileScope(origin, *stored);
  auto storage = SplitEdgeProfileForStorage(origin, *stored);
  Wipe(&*stored);
  if (!storage) {
    return false;
  }
  Wipe(&storage->legacy_json);
  if (!device || *device != device_id || !scope || account.empty())
    return false;
  const auto scoped_account =
      EdgeWorkspaceKeychainAccount(*parsed, scope->first, scope->second);
  if (scoped_account.empty())
    return false;
  auto scoped = CopyStoredSecret(kEdgeService, scoped_account, false);
  if (!scoped.has_value())
    return false;
  if (*scoped) {
    const auto scoped_device = EdgeProfileDeviceId(origin, **scoped);
    const auto scoped_scope = EdgeProfileScope(origin, **scoped);
    Wipe(&**scoped);
    if (!scoped_device || !scoped_scope || *scoped_scope != *scope)
      return false;
    // A replacement pairing must never be deleted by revoking an old one.
    if (*scoped_device == device_id &&
        !DeleteSecret(kEdgeService, scoped_account, true, true))
      return false;
  }
  if (!DeleteSecret(kEdgeService, account, true))
    return false;
  return DeleteSecret(kEdgeGatewayService, storage->gateway_account,
                      /*allow_ui=*/true, /*missing_ok=*/true);
}

class KeychainEdgeCredentialProvider : public EdgeCredentialProvider {
 public:
  void ReadAuthorizedEdgeProfile(GURL origin, Callback reply) override {
    PostProfile(std::move(origin), false, std::move(reply));
  }

  void ReadAuthorizedEdgeWorkspaceProfile(GURL origin, std::string principal,
                                           std::string workspace,
                                           Callback reply) override {
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, kStoreTraits,
        base::BindOnce(&ReadWorkspaceProfileBlocking, std::move(origin),
                       std::move(principal), std::move(workspace)),
        std::move(reply));
  }

  void RetryEdgeProfileAuthorization(GURL origin, Callback reply) override {
    PostProfile(std::move(origin), true, std::move(reply));
  }

  void StoreEdgeProfile(GURL origin,
                        std::string profile_json,
                        MutationCallback reply) override {
    // Shutdown drops the reply with the task. It is not run twice.
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, kStoreTraits,
        base::BindOnce(&StoreEdgeProfileBlocking, std::move(origin),
                       std::move(profile_json), true),
        std::move(reply));
  }

  void StoreEdgeWorkspaceProfile(GURL origin, std::string profile_json,
                                 MutationCallback reply) override {
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, kStoreTraits,
        base::BindOnce(&StoreEdgeProfileBlocking, std::move(origin),
                       std::move(profile_json), false), std::move(reply));
  }

  void ReadAuthorizedEngineBearer(GURL origin, Callback reply) override {
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, kStoreTraits,
        base::BindOnce(&ReadEngineBearerBlocking, std::move(origin)),
        std::move(reply));
  }

  void DeleteEdgeProfile(GURL origin,
                         std::string device_id,
                         MutationCallback reply) override {
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, kStoreTraits,
        base::BindOnce(&DeleteEdgeProfileBlocking, std::move(origin),
                       std::move(device_id)),
        std::move(reply));
  }

 private:
  void PostProfile(GURL origin, bool allow_ui, Callback reply) {
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, kStoreTraits,
        base::BindOnce(&ReadEdgeProfileBlocking, std::move(origin), allow_ui),
        std::move(reply));
  }
};

}  // namespace

std::optional<EdgeOuterHeaders> ReadEdgeOuterHeaders(const GURL& origin) {
  const auto parsed = ParsedOrigin(origin);
  if (!parsed || parsed->scheme != "https") {
    return std::nullopt;
  }
  auto item = ReadEdgeProfileBlocking(origin, false);
  if (!item) {
    return std::nullopt;
  }
  auto headers = DecodeEdgeOuterHeaders(origin, *item);
  Wipe(&*item);
  return headers;
}

std::unique_ptr<EdgeCredentialProvider> CreateEdgeCredentialProvider() {
  return std::make_unique<KeychainEdgeCredentialProvider>();
}

}  // namespace magican::credential
