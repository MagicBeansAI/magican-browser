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
std::string SourceKey(const StoredSyncKey& active) {
  return base::HexEncodeLower(crypto::hash::Sha256(active.key));
}

struct PendingRotation {
  SyncRotationRequest request;
  std::string source_key;
};

std::optional<PendingRotation> DecodePendingRotation(std::string_view encoded) {
  const auto entry = base::JSONReader::ReadDict(encoded, base::JSON_PARSE_RFC);
  const auto* birthday = entry ? entry->FindString("birthday") : nullptr;
  const auto* version = entry ? entry->FindString("version") : nullptr;
  const auto* source_key = entry ? entry->FindString("source_key") : nullptr;
  const auto* operation = entry ? entry->FindString("operation") : nullptr;
  const auto* key = entry ? entry->FindString("replacement") : nullptr;
  const auto stored = key ? DecodeStoredSyncKey(*key) : std::nullopt;
  int64_t version_number = 0;
  if (!birthday || birthday->empty() || birthday->size() > 128 || !version ||
      !base::StringToInt64(*version, &version_number) || version_number < 0 ||
      !source_key || source_key->size() != 64 || !operation ||
      !base::Uuid::ParseLowercase(*operation).is_valid() || !stored ||
      stored->role != SyncKeyRole::kCreated) {
    return std::nullopt;
  }
  return PendingRotation{
      SyncRotationRequest{{*birthday, version_number}, *operation, *stored},
      *source_key,
  };
}

bool WritePendingRotation(const std::string& account,
                          const PendingRotation& pending,
                          bool replace) {
  auto encoded = base::WriteJson(
      base::DictValue()
          .Set("birthday", pending.request.checkpoint.birthday)
          .Set("version",
               base::NumberToString(pending.request.checkpoint.version))
          .Set("source_key", pending.source_key)
          .Set("operation", pending.request.id)
          .Set("replacement",
               EncodeStoredSyncKey(pending.request.replacement)));
  if (!encoded) {
    return false;
  }
  const bool saved = WriteBlocking(account, *encoded, replace);
  std::ranges::fill(*encoded, '\0');
  return saved;
}

#endif

}  // namespace

void ReadSyncKey(const std::string& sync_profile_id,
                 base::OnceCallback<void(std::optional<StoredSyncKey>)> reply) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, kKeychainTraits,
      base::BindOnce(&ReadBlocking, sync_profile_id), std::move(reply));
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

std::optional<std::string> RotateStoredSyncKey(
    const std::string& sync_profile_id,
    const SyncRotationCheckpoint& checkpoint,
    bool may_start,
    SyncRotationExchange exchange) {
#if BUILDFLAG(IS_MAC)
  if (!IsValidSyncProfileId(sync_profile_id) || checkpoint.birthday.empty() ||
      checkpoint.birthday.size() > 128 || checkpoint.version < 0) {
    return std::nullopt;
  }
  const auto active = ReadBlocking(sync_profile_id);
  if (!active) {
    return std::nullopt;
  }
  const std::string account = base::StrCat({"reset:", sync_profile_id});
  auto previous = credential::CopyGenericPassword(
      credential::kSyncKeyKeychainService, account, /*allow_ui=*/false);
  if (!previous.has_value()) {
    return std::nullopt;
  }
  std::optional<PendingRotation> pending;
  if (previous->has_value()) {
    pending = DecodePendingRotation(**previous);
    std::ranges::fill(**previous, '\0');
  } else if (may_start) {
    pending = PendingRotation{
        {checkpoint,
         base::Uuid::GenerateRandomV4().AsLowercaseString(),
         {GenerateSyncKey(), SyncKeyRole::kCreated}},
        SourceKey(*active),
    };
    if (!WritePendingRotation(account, *pending, /*replace=*/false)) {
      return std::nullopt;
    }
  }
  if (!pending) {
    return std::nullopt;
  }

  const bool already_promoted = active->key == pending->request.replacement.key;
  if (!already_promoted && pending->source_key != SourceKey(*active)) {
    return std::nullopt;
  }
  // Ordinary writes may advance the source version during a long upload.
  // The same birthday proves this operation never cut over. Reuse the staged
  // local key at the new checkpoint and let the hub replace stale batches.
  if (may_start && !already_promoted &&
      pending->request.checkpoint.birthday == checkpoint.birthday &&
      pending->request.checkpoint.version < checkpoint.version) {
    pending->request.checkpoint = checkpoint;
    if (!WritePendingRotation(account, *pending, /*replace=*/true)) {
      return std::nullopt;
    }
  }
  const bool current_checkpoint =
      pending->request.checkpoint.birthday == checkpoint.birthday &&
      pending->request.checkpoint.version == checkpoint.version;
  const bool may_upload = may_start && current_checkpoint && !already_promoted;
  auto result =
      UploadSyncRotation(pending->request, *active, may_upload, exchange);
  if (result == SyncRotationResult::kRetired && may_upload) {
    // A later confirmed reset retired this ID. Only its explicit receipt
    // permits discarding our pending key while the old generation is active.
    pending->request.id = base::Uuid::GenerateRandomV4().AsLowercaseString();
    pending->request.replacement = {GenerateSyncKey(), SyncKeyRole::kCreated};
    if (!WritePendingRotation(account, *pending, /*replace=*/true)) {
      return std::nullopt;
    }
    result = UploadSyncRotation(pending->request, *active, true, exchange);
  }
  if (result != SyncRotationResult::kCommitted) {
    return std::nullopt;
  }

  // Re-read after the network wait. A key changed outside this operation
  // cannot be replaced based on the earlier window's snapshot.
  const auto current = ReadBlocking(sync_profile_id);
  if (!current) {
    return std::nullopt;
  }
  if (current->key != pending->request.replacement.key) {
    if (SourceKey(*current) != pending->source_key) {
      return std::nullopt;
    }
    auto encoded = EncodeStoredSyncKey(pending->request.replacement);
    const bool promoted =
        WriteBlocking(sync_profile_id, encoded, /*replace=*/true);
    std::ranges::fill(encoded, '\0');
    if (!promoted) {
      return std::nullopt;
    }
  }
  return pending->request.id;
#else
  return std::nullopt;
#endif
}

void AcknowledgeStoredSyncRotation(const std::string& sync_profile_id,
                                   const std::string& request_id) {
#if BUILDFLAG(IS_MAC)
  base::ThreadPool::PostTask(
      FROM_HERE, kKeychainTraits,
      base::BindOnce(
          [](const std::string& profile_id, const std::string& id) {
            const std::string account = base::StrCat({"reset:", profile_id});
            auto secret = credential::CopyGenericPassword(
                credential::kSyncKeyKeychainService, account,
                /*allow_ui=*/false);
            if (!secret.has_value() || !secret->has_value()) {
              return;
            }
            const auto pending = DecodePendingRotation(**secret);
            std::ranges::fill(**secret, '\0');
            const auto active = ReadBlocking(profile_id);
            if (!pending || pending->request.id != id || !active ||
                active->key != pending->request.replacement.key) {
              return;
            }
            credential::DeleteGenericPassword(
                credential::kSyncKeyKeychainService, account,
                /*allow_ui=*/false, /*missing_ok=*/true);
          },
          sync_profile_id, request_id));
#endif
}

}  // namespace magican::sync
