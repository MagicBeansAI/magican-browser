// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_key_store.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/task/thread_pool.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/credential/credential_mac.h"  // nogncheck
#endif

namespace magican::sync {

namespace {

constexpr base::TaskTraits kKeychainTraits = {
    base::MayBlock(), base::TaskPriority::USER_VISIBLE,
    base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN};

std::optional<StoredSyncKey> ReadBlocking(const std::string& account) {
#if BUILDFLAG(IS_MAC)
  auto secret = credential::CopyGenericPassword(kSyncKeyKeychainService,
                                                account, /*allow_ui=*/false);
  if (!secret.has_value() || !secret->has_value()) {
    return std::nullopt;
  }
  return DecodeStoredSyncKey(**secret);
#else
  return std::nullopt;
#endif
}

bool WriteBlocking(const std::string& account,
                   const std::string& secret,
                   bool replace) {
#if BUILDFLAG(IS_MAC)
  if (!replace && ReadBlocking(account)) {
    return false;
  }
  return credential::StoreGenericPassword(kSyncKeyKeychainService, account,
                                          secret, /*allow_ui=*/false);
#else
  return false;
#endif
}

}  // namespace

void ReadSyncKey(const std::string& sync_profile_id,
                 base::OnceCallback<void(std::optional<StoredSyncKey>)> reply) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, kKeychainTraits, base::BindOnce(&ReadBlocking, sync_profile_id),
      std::move(reply));
}

void WriteSyncKey(const std::string& sync_profile_id,
                  const StoredSyncKey& key,
                  bool replace,
                  base::OnceCallback<void(bool)> reply) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, kKeychainTraits,
      base::BindOnce(&WriteBlocking, sync_profile_id, EncodeStoredSyncKey(key),
                     replace),
      std::move(reply));
}

}  // namespace magican::sync
