// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_edge.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_policy.h"

namespace magican::credential {
namespace {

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

std::optional<std::string> ReadEdgeProfileBlocking(GURL origin, bool allow_ui) {
  const std::optional<ApiOrigin> parsed = ParsedOrigin(origin);
  if (!parsed) {
    return std::nullopt;
  }
  const std::string account = EdgeKeychainAccount(*parsed);
  if (account.empty()) {
    return std::nullopt;
  }
  base::expected<std::optional<std::string>, std::string> blob =
      CopyGenericPassword(kEdgeService, account, allow_ui);
  if (!blob.has_value() || !blob->has_value()) {
    return std::nullopt;
  }
  std::string raw = std::move(**blob);
  std::optional<std::string> accepted = AcceptedEdgeProfile(origin, raw);
  Wipe(&raw);
  return accepted;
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
      CopyGenericPassword(kEngineSessionService, account, false);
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

bool StoreEdgeProfileBlocking(GURL origin, std::string profile_json) {
  const std::optional<ApiOrigin> parsed = ParsedOrigin(origin);
  if (!parsed || !AcceptedEdgeProfile(origin, profile_json)) {
    Wipe(&profile_json);
    return false;
  }
  const std::string account = EdgeKeychainAccount(*parsed);
  if (account.empty()) {
    Wipe(&profile_json);
    return false;
  }
  const bool stored =
      StoreGenericPassword(kEdgeService, account, profile_json, true);
  Wipe(&profile_json);
  return stored;
}

bool DeleteEdgeProfileBlocking(GURL origin, std::string device_id) {
  const std::optional<ApiOrigin> parsed = ParsedOrigin(origin);
  if (!parsed) {
    return false;
  }
  const std::string account = EdgeKeychainAccount(*parsed);
  std::optional<std::string> stored = ReadEdgeProfileBlocking(origin, false);
  if (!stored) {
    return false;
  }
  const std::optional<std::string> device =
      EdgeProfileDeviceId(origin, *stored);
  Wipe(&*stored);
  if (!device || *device != device_id || account.empty()) {
    return false;
  }
  return DeleteGenericPassword(kEdgeService, account, true);
}

class KeychainEdgeCredentialProvider : public EdgeCredentialProvider {
 public:
  void ReadAuthorizedEdgeProfile(GURL origin, Callback reply) override {
    PostProfile(std::move(origin), false, std::move(reply));
  }

  void RetryEdgeProfileAuthorization(GURL origin, Callback reply) override {
    PostProfile(std::move(origin), true, std::move(reply));
  }

  void StoreEdgeProfile(GURL origin,
                        std::string profile_json,
                        MutationCallback reply) override {
    // Shutdown drops the reply with the task. It is not run twice.
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock()},
        base::BindOnce(&StoreEdgeProfileBlocking, std::move(origin),
                       std::move(profile_json)),
        std::move(reply));
  }

  void ReadAuthorizedEngineBearer(GURL origin, Callback reply) override {
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock()},
        base::BindOnce(&ReadEngineBearerBlocking, std::move(origin)),
        std::move(reply));
  }

  void DeleteEdgeProfile(GURL origin,
                         std::string device_id,
                         MutationCallback reply) override {
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock()},
        base::BindOnce(&DeleteEdgeProfileBlocking, std::move(origin),
                       std::move(device_id)),
        std::move(reply));
  }

 private:
  void PostProfile(GURL origin, bool allow_ui, Callback reply) {
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock()},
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
  const std::string account = EdgeKeychainAccount(*parsed);
  if (account.empty()) {
    return std::nullopt;
  }
  auto item = CopyGenericPassword(kEdgeService, account, false);
  if (!item || !*item) {
    return std::nullopt;
  }
  auto headers = DecodeEdgeOuterHeaders(origin, **item);
  Wipe(&**item);
  return headers;
}

std::unique_ptr<EdgeCredentialProvider> CreateEdgeCredentialProvider() {
  return std::make_unique<KeychainEdgeCredentialProvider>();
}

}  // namespace magican::credential
