// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/startup_store.h"

#include "base/containers/span.h"
#include "base/strings/string_number_conversions.h"
#include "crypto/aead.h"
#include "crypto/random.h"

namespace magican::startup {

SealingCipher::SealingCipher() = default;
SealingCipher::~SealingCipher() = default;

KeyStatus SealingCipher::status() const {
  return status_;
}

void SealingCipher::Install(KeyKind kind,
                            std::string key_id,
                            std::vector<uint8_t> key) {
  if (!KeyQualifies(kind) || key_id.empty() ||
      key.size() != crypto::aead::KeySizeFor(crypto::aead::AES_256_GCM)) {
    return;
  }
  status_ = KeyStatus{kind, std::move(key_id)};
  key_ = std::move(key);
}

std::optional<std::string> SealingCipher::Encrypt(std::string_view plaintext) {
  if (!KeyQualifies(status_.kind) ||
      key_.size() != crypto::aead::KeySizeFor(crypto::aead::AES_256_GCM)) {
    return std::nullopt;
  }
  std::vector<uint8_t> packed = crypto::RandBytesAsVector(
      crypto::aead::NonceSizeFor(crypto::aead::AES_256_GCM));
  const std::vector<uint8_t> sealed = crypto::aead::Seal(
      crypto::aead::AES_256_GCM, key_, base::as_byte_span(plaintext), packed,
      base::span<const uint8_t>());
  if (sealed.empty()) {
    return std::nullopt;
  }
  packed.insert(packed.end(), sealed.begin(), sealed.end());
  return base::HexEncodeLower(packed);
}

std::optional<std::string> SealingCipher::Decrypt(std::string_view) {
  return std::nullopt;
}

MemoryStartupStore::MemoryStartupStore() = default;
MemoryStartupStore::~MemoryStartupStore() = default;

std::optional<StartupRecord> MemoryStartupStore::Read(
    std::string_view profile_id) {
  const auto it = records_.find(profile_id);
  if (it == records_.end()) {
    return std::nullopt;
  }
  return it->second;
}

bool MemoryStartupStore::Write(std::string_view profile_id,
                               const StartupRecord& record) {
  records_.insert_or_assign(std::string(profile_id), record);
  return true;
}

const StartupRecord* MemoryStartupStore::Find(
    std::string_view profile_id) const {
  const auto it = records_.find(profile_id);
  if (it == records_.end()) {
    return nullptr;
  }
  return &it->second;
}

}  // namespace magican::startup
