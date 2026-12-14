// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_rotation.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "base/base64.h"
#include "base/strings/string_number_conversions.h"
#include "base/time/time.h"
#include "components/sync/model/crypto/key_derivation_params.h"
#include "components/sync/nigori/cross_user_sharing_keys.h"
#include "components/sync/nigori/cryptographer_impl.h"
#include "components/sync/protocol/entity_specifics.pb.h"
#include "components/sync/protocol/nigori_specifics.pb.h"
#include "components/sync/protocol/password_specifics.pb.h"

namespace magican::sync {
namespace {

using syncer::CryptographerImpl;
using syncer::KeyDerivationParams;

std::optional<int64_t> ReadVersion(const base::DictValue& dict,
                                   std::string_view field) {
  const auto* raw = dict.FindString(field);
  int64_t value = 0;
  if (!raw || !base::StringToInt64(*raw, &value) || value < 0) {
    return std::nullopt;
  }
  return value;
}

bool ReadSpecifics(const std::string* value, sync_pb::EntitySpecifics& result) {
  std::string bytes;
  return value && value->size() <= 512 * 1024 &&
         base::Base64Decode(*value, &bytes) && result.ParseFromString(bytes);
}

std::optional<KeyDerivationParams> ExistingDerivation(
    const sync_pb::NigoriSpecifics& nigori) {
  switch (nigori.custom_passphrase_key_derivation_method()) {
    case sync_pb::NigoriSpecifics::UNSPECIFIED:
    case sync_pb::NigoriSpecifics::PBKDF2_HMAC_SHA1_1003:
      return KeyDerivationParams::CreateForPbkdf2();
    case sync_pb::NigoriSpecifics::SCRYPT_8192_8_11: {
      std::string salt;
      if (!base::Base64Decode(nigori.custom_passphrase_key_derivation_salt(),
                              &salt) ||
          salt.empty() || salt.size() > 32) {
        return std::nullopt;
      }
      return KeyDerivationParams::CreateForScrypt(salt);
    }
  }
  return std::nullopt;
}

bool SelectKey(CryptographerImpl& cryptographer,
               const SyncKey& key,
               const KeyDerivationParams& params) {
  auto passphrase = SyncKeyToPassphrase(key);
  const bool derived =
      !cryptographer.RotateDefaultKeyByDerivation(passphrase, params).empty();
  std::ranges::fill(passphrase, '\0');
  return derived;
}

bool Reencrypt(sync_pb::EncryptedData& encrypted,
               const CryptographerImpl& old,
               const CryptographerImpl& replacement) {
  std::string clear;
  const bool rewritten = old.DecryptToString(encrypted, &clear) &&
                         replacement.EncryptString(clear, &encrypted);
  std::ranges::fill(clear, '\0');
  return rewritten;
}

std::optional<base::ListValue> RewritePage(
    const base::ListValue& records,
    const CryptographerImpl& old,
    const CryptographerImpl& replacement) {
  if (records.size() > 32) {
    return std::nullopt;
  }
  base::ListValue rewritten;
  for (const auto& record : records) {
    const auto* row = record.GetIfDict();
    const auto* id = row ? row->FindString("id") : nullptr;
    sync_pb::EntitySpecifics specifics;
    if (!id || id->empty() || id->size() > 512 ||
        !ReadSpecifics(row->FindString("specifics"), specifics)) {
      return std::nullopt;
    }
    if (specifics.has_password()) {
      auto* password = specifics.mutable_password();
      if (!password->has_encrypted() ||
          !Reencrypt(*password->mutable_encrypted(), old, replacement) ||
          (password->has_encrypted_notes_backup() &&
           !Reencrypt(*password->mutable_encrypted_notes_backup(), old,
                      replacement))) {
        return std::nullopt;
      }
    } else if (!specifics.has_encrypted() ||
               !Reencrypt(*specifics.mutable_encrypted(), old, replacement)) {
      return std::nullopt;
    }
    rewritten.Append(base::DictValue().Set("id", *id).Set(
        "specifics", base::Base64Encode(specifics.SerializeAsString())));
  }
  return rewritten;
}

}  // namespace

bool UploadSyncRotation(const SyncRotationRequest& rotation,
                        const StoredSyncKey& active,
                        bool may_upload,
                        SyncRotationExchange exchange) {
  const auto send = [&](base::DictValue action) {
    return exchange(base::DictValue()
                        .Set("request_id", rotation.id)
                        .Set("expected_birthday", rotation.checkpoint.birthday)
                        .Set("expected_version",
                             base::NumberToString(rotation.checkpoint.version))
                        .Set("action", std::move(action)));
  };
  const auto commit = [&] {
    const auto result = send(base::DictValue().Set("type", "commit"));
    const auto* id = result ? result->FindString("request_id") : nullptr;
    const auto* birthday = result ? result->FindString("birthday") : nullptr;
    const auto version =
        result ? ReadVersion(*result, "version") : std::nullopt;
    return id && *id == rotation.id && birthday && !birthday->empty() &&
           *birthday != rotation.checkpoint.birthday && version &&
           *version > rotation.checkpoint.version;
  };
  if (commit()) {
    return true;
  }
  if (!may_upload) {
    return false;
  }

  auto page = send(base::DictValue().Set("type", "read").Set("after", "0"));
  sync_pb::EntitySpecifics current;
  if (!page || !ReadSpecifics(page->FindString("nigori"), current) ||
      !current.has_nigori()) {
    return false;
  }
  const auto& nigori = current.nigori();
  if (nigori.passphrase_type() != sync_pb::NigoriSpecifics::CUSTOM_PASSPHRASE) {
    return false;
  }
  const auto old_params = ExistingDerivation(nigori);
  auto old = CryptographerImpl::CreateEmpty();
  auto replacement = CryptographerImpl::CreateEmpty();
  const std::string salt = rotation.id.substr(0, 32);
  const auto new_params = KeyDerivationParams::CreateForScrypt(salt);
  if (!old_params || !SelectKey(*old, active.key, *old_params) ||
      !old->CanDecrypt(nigori.encryption_keybag()) ||
      !SelectKey(*replacement, rotation.replacement.key, new_params)) {
    return false;
  }
  // Verify the custom passphrase against authenticated ciphertext, not just
  // the key name, including when there are no browser records to rewrite.
  std::string old_keybag;
  sync_pb::EncryptionKeys keys;
  const bool verified =
      old->DecryptToString(nigori.encryption_keybag(), &old_keybag) &&
      keys.ParseFromString(old_keybag);
  std::ranges::fill(old_keybag, '\0');
  if (!verified) {
    return false;
  }
  // These separate keys serve incoming invitations. Retain them without
  // giving the new Nigori the retired browser-data keys.
  auto sharing = syncer::CrossUserSharingKeys::CreateEmpty();
  for (const auto& key : keys.cross_user_sharing_private_key()) {
    if (!sharing.AddKeyPairFromProto(key)) {
      return false;
    }
  }
  if (nigori.has_cross_user_sharing_public_key() &&
      !sharing.HasKeyPair(nigori.cross_user_sharing_public_key().version())) {
    return false;
  }
  replacement->ReplaceCrossUserSharingKeys(std::move(sharing));

  sync_pb::EntitySpecifics next;
  auto* next_nigori = next.mutable_nigori();
  *next_nigori->mutable_encryption_keybag() =
      replacement->ExportEncryptedKeyBag();
  if (nigori.has_cross_user_sharing_public_key()) {
    *next_nigori->mutable_cross_user_sharing_public_key() =
        nigori.cross_user_sharing_public_key();
  }
  next_nigori->set_keybag_is_frozen(true);
  next_nigori->set_encrypt_everything(true);
  next_nigori->set_passphrase_type(sync_pb::NigoriSpecifics::CUSTOM_PASSPHRASE);
  next_nigori->set_custom_passphrase_key_derivation_method(
      sync_pb::NigoriSpecifics::SCRYPT_8192_8_11);
  // Chromium's scrypt salt is bounded to 32 bytes. The operation ID is public.
  next_nigori->set_custom_passphrase_key_derivation_salt(
      base::Base64Encode(salt));
  next_nigori->set_custom_passphrase_time(
      base::Time::Now().InMillisecondsSinceUnixEpoch());

  const auto started =
      send(base::DictValue()
               .Set("type", "begin")
               .Set("nigori", base::Base64Encode(next.SerializeAsString())));
  if (!started || !started->FindBool("staged").value_or(false)) {
    return false;
  }

  int64_t after = 0;
  while (page) {
    const auto* records = page->FindList("records");
    if (!records) {
      return false;
    }
    const auto* next_value = page->Find("next");
    if (!next_value || next_value->is_none() != records->empty()) {
      return false;
    }
    if (records->empty()) {
      return commit();
    }
    const auto cursor = ReadVersion(*page, "next");
    if (!cursor || *cursor <= after || *cursor > rotation.checkpoint.version) {
      return false;
    }
    auto rewritten = RewritePage(*records, *old, *replacement);
    if (!rewritten) {
      return false;
    }
    const auto staged = send(base::DictValue()
                                 .Set("type", "upload")
                                 .Set("records", std::move(*rewritten)));
    if (!staged || !staged->FindBool("staged").value_or(false)) {
      return false;
    }
    after = *cursor;
    page = send(base::DictValue()
                    .Set("type", "read")
                    .Set("after", base::NumberToString(after)));
  }
  return false;
}

}  // namespace magican::sync
