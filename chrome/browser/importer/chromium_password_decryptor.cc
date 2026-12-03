// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_password_decryptor.h"

#include <algorithm>
#include <vector>

#include "crypto/aes_cbc.h"
#include "crypto/kdf.h"
#include "crypto/secure_util.h"
#include "crypto/subtle_passkey.h"

namespace importer {

namespace {

// Fixed by Chromium's macOS password store (os_crypt KeychainKeyProvider).
constexpr auto kSalt =
    std::to_array<uint8_t>({'s', 'a', 'l', 't', 'y', 's', 'a', 'l', 't'});
constexpr uint32_t kIterations = 1003;
constexpr auto kV10Prefix = std::to_array<uint8_t>({'v', '1', '0'});

}  // namespace

// Declared (and allowed) in crypto/subtle_passkey.h: the PBKDF2 parameters
// of Chromium's macOS password store can't change, because every saved
// password depends on them.
crypto::SubtlePassKey MakeCryptoPassKeyForChromiumSafeStorage() {
  return crypto::SubtlePassKey();
}

SafeStorageKey::SafeStorageKey(base::span<const uint8_t, kSize> bytes) {
  base::span(bytes_).copy_from(bytes);
}

SafeStorageKey::SafeStorageKey(SafeStorageKey&& other) {
  base::span(bytes_).copy_from(other.bytes_);
  other.Clear();
}

SafeStorageKey& SafeStorageKey::operator=(SafeStorageKey&& other) {
  if (this != &other) {
    base::span(bytes_).copy_from(other.bytes_);
    other.Clear();
  }
  return *this;
}

SafeStorageKey::~SafeStorageKey() {
  Clear();
}

void SafeStorageKey::Clear() {
  crypto::SecureZeroBuffer(bytes_);
}

SafeStorageKey DeriveSafeStorageKey(
    base::span<const uint8_t> keychain_password) {
  std::array<uint8_t, SafeStorageKey::kSize> key_bytes;
  crypto::kdf::Pbkdf2HmacSha1({.iterations = kIterations}, keychain_password,
                              kSalt, key_bytes,
                              MakeCryptoPassKeyForChromiumSafeStorage());
  SafeStorageKey key(key_bytes);
  crypto::SecureZeroBuffer(key_bytes);
  return key;
}

std::optional<std::string> DecryptChromiumPasswordV10(
    const SafeStorageKey& key,
    base::span<const uint8_t> blob) {
  if (blob.size() <= kV10Prefix.size() ||
      blob.first(kV10Prefix.size()) != base::span(kV10Prefix)) {
    return std::nullopt;
  }
  base::span<const uint8_t> ciphertext = blob.subspan(kV10Prefix.size());
  if (ciphertext.size() % crypto::aes_cbc::kBlockSize != 0) {
    return std::nullopt;
  }
  std::array<uint8_t, crypto::aes_cbc::kBlockSize> iv;
  iv.fill(' ');
  // The ciphertext is the browser's own on-disk data, not attacker input
  // answered back to anyone, so there is no padding oracle here.
  std::optional<std::vector<uint8_t>> plaintext =
      crypto::aes_cbc::Decrypt(key.bytes(), iv, ciphertext);
  if (!plaintext) {
    return std::nullopt;
  }
  std::string result(plaintext->begin(), plaintext->end());
  crypto::SecureZeroBuffer(*plaintext);
  return result;
}

}  // namespace importer
