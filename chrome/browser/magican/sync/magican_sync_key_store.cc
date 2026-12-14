// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_key_store.h"

#include <algorithm>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/thread_pool.h"
#include "base/uuid.h"
#include "build/build_config.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/credential/credential_mac.h"  // nogncheck
#include "crypto/hash.h"
#endif

namespace magican::sync {

namespace {

constexpr base::TaskTraits kKeychainTraits = {
    base::MayBlock(), base::TaskPriority::USER_VISIBLE,
    base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN};

std::optional<StoredSyncKey> ReadBlocking(const std::string& account) {
#if BUILDFLAG(IS_MAC)
  auto secret = credential::CopyGenericPassword(
      credential::kSyncKeyKeychainService, account, /*allow_ui=*/false);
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
  return credential::StoreGenericPassword(credential::kSyncKeyKeychainService,
                                          account, secret, /*allow_ui=*/false,
                                          /*replace_existing=*/replace);
#else
  return false;
#endif
}

#if BUILDFLAG(IS_MAC)
bool IsSamePreparedRotation(std::string_view encoded,
                            const std::string& birthday,
                            const std::string& version,
                            const std::string& source_key) {
  const auto entry = base::JSONReader::ReadDict(encoded, base::JSON_PARSE_RFC);
  const std::string* stored_birthday =
      entry ? entry->FindString("birthday") : nullptr;
  const std::string* stored_version =
      entry ? entry->FindString("version") : nullptr;
  const std::string* stored_source_key =
      entry ? entry->FindString("source_key") : nullptr;
  const std::string* operation =
      entry ? entry->FindString("operation") : nullptr;
  const std::string* key = entry ? entry->FindString("replacement") : nullptr;
  const auto stored = key ? DecodeStoredSyncKey(*key) : std::nullopt;
  return stored_birthday && *stored_birthday == birthday && stored_version &&
         *stored_version == version && stored_source_key &&
         *stored_source_key == source_key && operation &&
         base::Uuid::ParseLowercase(*operation).is_valid() && stored &&
         stored->role == SyncKeyRole::kCreated;
}
#endif

bool PrepareRotationBlocking(const std::string& sync_profile_id,
                             const std::string& birthday,
                             int64_t version) {
#if BUILDFLAG(IS_MAC)
  // The pending entry cannot alias a sync profile ID. Keep the active key in
  // its original item so an interruption never changes decryption authority.
  if (!IsValidSyncProfileId(sync_profile_id) || birthday.empty() ||
      birthday.size() > 128 || version < 0) {
    return false;
  }
  const auto active = ReadBlocking(sync_profile_id);
  if (!active) {
    return false;
  }
  // The verified set owner can prepare on a remaining Mac after the Mac
  // that created the old code is lost. The replacement is owned locally.
  const std::string account = base::StrCat({"reset:", sync_profile_id});
  const std::string checkpoint = base::NumberToString(version);
  // A new local key must not inherit an outstanding rotation, even if the
  // engine checkpoint has not changed. This proof is Keychain-local.
  const std::string source_key =
      base::HexEncodeLower(crypto::hash::Sha256(active->key));
  const auto read = [&] {
    return credential::CopyGenericPassword(credential::kSyncKeyKeychainService,
                                           account, /*allow_ui=*/false);
  };
  auto previous = read();
  if (!previous.has_value()) {
    return false;
  }
  if (previous->has_value()) {
    return IsSamePreparedRotation(**previous, birthday, checkpoint, source_key);
  }

  auto encoded = base::WriteJson(
      base::DictValue()
          .Set("birthday", birthday)
          .Set("version", checkpoint)
          .Set("source_key", source_key)
          .Set("operation", base::Uuid::GenerateRandomV4().AsLowercaseString())
          .Set("replacement", EncodeStoredSyncKey(
                                  {GenerateSyncKey(), SyncKeyRole::kCreated})));
  if (!encoded) {
    return false;
  }
  const bool saved = WriteBlocking(account, *encoded, /*replace=*/false);
  std::ranges::fill(*encoded, '\0');
  if (saved) {
    return true;
  }
  // Another Settings window may have prepared the same exact generation.
  // Adopt only its durable matching entry and never replace a pending key.
  previous = read();
  return previous.has_value() && previous->has_value() &&
         IsSamePreparedRotation(**previous, birthday, checkpoint, source_key);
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

void PrepareSyncCodeRotation(const std::string& sync_profile_id,
                             const std::string& birthday,
                             int64_t version,
                             base::OnceCallback<void(bool)> reply) {
  auto callbacks = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, kKeychainTraits,
          base::BindOnce(&PrepareRotationBlocking, sync_profile_id, birthday,
                         version),
          std::move(callbacks.first))) {
    std::move(callbacks.second).Run(false);
  }
}

}  // namespace magican::sync
