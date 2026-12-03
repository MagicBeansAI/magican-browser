// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_KEY_H_
#define CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_KEY_H_

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace magican::sync {

// The sync key of one sync profile (design §5): 32 random bytes made by the
// first Mac, kept in each Mac's Keychain, given to Chromium as the custom
// passphrase. The Magician engine never holds it.
inline constexpr size_t kSyncKeyBytes = 32;
using SyncKey = std::array<uint8_t, kSyncKeyBytes>;

// How this Mac got the key. Only the Mac that made it may set the custom
// passphrase on the hub; a Mac that joined with a code only decrypts, so a
// wrong code can never re-key a sync profile.
enum class SyncKeyRole { kCreated, kJoined };

struct StoredSyncKey {
  SyncKey key;
  SyncKeyRole role = SyncKeyRole::kCreated;
};

SyncKey GenerateSyncKey();

// The custom passphrase: the key as 64 lowercase hex characters, the same on
// every Mac.
std::string SyncKeyToPassphrase(const SyncKey& key);

// The sync code shown on the first Mac and typed (or scanned) on the next:
// the key and a 4-byte checksum in RFC 4648 base32, in groups of four
// separated by "-" (58 characters, 15 groups).
std::string SyncKeyToCode(const SyncKey& key);

// Parses a sync code: case-insensitive, ignoring "-" and whitespace.
// nullopt for anything malformed or with a wrong checksum.
std::optional<SyncKey> SyncKeyFromCode(std::string_view code);

// The Keychain secret: "v1:created:<hex>" or "v1:joined:<hex>".
std::string EncodeStoredSyncKey(const StoredSyncKey& stored);
std::optional<StoredSyncKey> DecodeStoredSyncKey(std::string_view secret);

}  // namespace magican::sync

#endif  // CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_KEY_H_
