// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_IMPORTER_CHROMIUM_PASSWORD_DECRYPTOR_H_
#define CHROME_BROWSER_IMPORTER_CHROMIUM_PASSWORD_DECRYPTOR_H_

#include <stddef.h>
#include <stdint.h>

#include <array>
#include <optional>
#include <string>

#include "base/containers/span.h"
#include "base/functional/callback.h"
#include "base/types/expected.h"

// Decryption of passwords saved by a Chromium-family browser on macOS. Runs in
// the browser process only: the import process never holds a key.
namespace importer {

// Why the Safe Storage key could not be read. Each one skips password import
// and offers the CSV fallback; the rest of the import continues.
enum class SafeStorageKeyStatus {
  // The user clicked Deny on the macOS prompt, or failed authentication.
  kDenied,
  // The browser has no Safe Storage item (it never saved a password).
  kNotFound,
  // The keychain is locked and can't prompt right now.
  kLocked,
  // Anything else.
  kError,
};

// The 16-byte AES key that decrypts one browser's saved passwords. Move-only;
// zeroes its bytes when destroyed or moved from. Never persisted, logged or
// sent over IPC.
class SafeStorageKey {
 public:
  static constexpr size_t kSize = 16;

  explicit SafeStorageKey(base::span<const uint8_t, kSize> bytes);
  SafeStorageKey(SafeStorageKey&& other);
  SafeStorageKey& operator=(SafeStorageKey&& other);
  SafeStorageKey(const SafeStorageKey&) = delete;
  SafeStorageKey& operator=(const SafeStorageKey&) = delete;
  ~SafeStorageKey();

  base::span<const uint8_t, kSize> bytes() const { return bytes_; }

  // A second key with the same bytes, for a per-browser cache that hands one
  // keychain read to several source profiles.
  SafeStorageKey Clone() const;

 private:
  void Clear();

  std::array<uint8_t, kSize> bytes_;
};

// Reads a browser's Safe Storage key. Runs on a worker thread and may block
// on the macOS keychain prompt.
using SafeStorageKeyReader =
    base::OnceCallback<base::expected<SafeStorageKey, SafeStorageKeyStatus>()>;

// Derives the key from the keychain password: PBKDF2-HMAC-SHA1 with the salt
// "saltysalt" and 1003 iterations, as Chromium's KeychainKeyProvider does.
SafeStorageKey DeriveSafeStorageKey(
    base::span<const uint8_t> keychain_password);

// Decrypts one `password_value` blob: "v10" followed by AES-128-CBC
// ciphertext, IV of 16 spaces, PKCS#7 padding. Returns nullopt for any other
// version prefix, when decryption fails, and when the plaintext is not a
// password Chromium could have saved: empty, not valid UTF-8, or containing a
// control character. A wrong key passes the padding check about once in 255
// rows; the plaintext check turns that garbage into "couldn't decrypt". The
// caller owns the plaintext and should clear it when done.
std::optional<std::string> DecryptChromiumPasswordV10(
    const SafeStorageKey& key,
    base::span<const uint8_t> blob);

}  // namespace importer

#endif  // CHROME_BROWSER_IMPORTER_CHROMIUM_PASSWORD_DECRYPTOR_H_
