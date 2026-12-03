// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_key.h"

#include <algorithm>
#include <vector>

#include "base/containers/span.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "crypto/hash.h"
#include "crypto/random.h"

namespace magican::sync {

namespace {

constexpr char kBase32Alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
constexpr size_t kChecksumBytes = 4;
constexpr size_t kCodeGroup = 4;
// Domain separation for the checksum.
constexpr std::string_view kChecksumDomain = "magican-sync-code-v1";
constexpr std::string_view kStoredPrefix = "v1:";
constexpr std::string_view kCreated = "created:";
constexpr std::string_view kJoined = "joined:";

std::array<uint8_t, kChecksumBytes> Checksum(const SyncKey& key) {
  std::vector<uint8_t> input(kChecksumDomain.begin(), kChecksumDomain.end());
  input.insert(input.end(), key.begin(), key.end());
  const auto digest = crypto::hash::Sha256(input);
  std::array<uint8_t, kChecksumBytes> checksum;
  std::copy_n(digest.begin(), kChecksumBytes, checksum.begin());
  return checksum;
}

std::string Base32Encode(base::span<const uint8_t> bytes) {
  std::string out;
  uint32_t buffer = 0;
  int bits = 0;
  for (const uint8_t byte : bytes) {
    buffer = (buffer << 8) | byte;
    bits += 8;
    while (bits >= 5) {
      out.push_back(kBase32Alphabet[(buffer >> (bits - 5)) & 0x1f]);
      bits -= 5;
    }
  }
  if (bits > 0) {
    out.push_back(kBase32Alphabet[(buffer << (5 - bits)) & 0x1f]);
  }
  return out;
}

std::optional<std::vector<uint8_t>> Base32Decode(std::string_view text) {
  std::vector<uint8_t> out;
  uint32_t buffer = 0;
  int bits = 0;
  for (const char c : text) {
    int value;
    if (c >= 'A' && c <= 'Z') {
      value = c - 'A';
    } else if (c >= '2' && c <= '7') {
      value = c - '2' + 26;
    } else {
      return std::nullopt;
    }
    buffer = (buffer << 5) | static_cast<uint32_t>(value);
    bits += 5;
    if (bits >= 8) {
      out.push_back(static_cast<uint8_t>((buffer >> (bits - 8)) & 0xff));
      bits -= 8;
    }
  }
  // The leftover bits are padding and must be zero.
  if ((buffer & ((1u << bits) - 1)) != 0) {
    return std::nullopt;
  }
  return out;
}

std::optional<SyncKey> KeyFromHex(std::string_view hex) {
  if (hex.size() != 2 * kSyncKeyBytes) {
    return std::nullopt;
  }
  for (const char c : hex) {
    if (!base::IsAsciiDigit(c) && !(c >= 'a' && c <= 'f')) {
      return std::nullopt;
    }
  }
  SyncKey key;
  if (!base::HexStringToSpan(hex, key)) {
    return std::nullopt;
  }
  return key;
}

}  // namespace

SyncKey GenerateSyncKey() {
  SyncKey key;
  crypto::RandBytes(key);
  return key;
}

std::string SyncKeyToPassphrase(const SyncKey& key) {
  return base::ToLowerASCII(base::HexEncode(key));
}

std::string SyncKeyToCode(const SyncKey& key) {
  std::vector<uint8_t> bytes(key.begin(), key.end());
  const auto checksum = Checksum(key);
  bytes.insert(bytes.end(), checksum.begin(), checksum.end());
  const std::string encoded = Base32Encode(bytes);
  std::string code;
  for (size_t i = 0; i < encoded.size(); ++i) {
    if (i > 0 && i % kCodeGroup == 0) {
      code.push_back('-');
    }
    code.push_back(encoded[i]);
  }
  return code;
}

std::optional<SyncKey> SyncKeyFromCode(std::string_view code) {
  std::string compact;
  for (const char c : code) {
    if (c == '-' || base::IsAsciiWhitespace(c)) {
      continue;
    }
    compact.push_back(base::ToUpperASCII(c));
  }
  std::optional<std::vector<uint8_t>> bytes = Base32Decode(compact);
  if (!bytes || bytes->size() != kSyncKeyBytes + kChecksumBytes) {
    return std::nullopt;
  }
  // Leftover zero bits count as padding, so an extra "A" still decodes to
  // the same bytes. Only the canonical encoding of those bytes is a code.
  if (Base32Encode(*bytes) != compact) {
    return std::nullopt;
  }
  SyncKey key;
  std::copy_n(bytes->begin(), kSyncKeyBytes, key.begin());
  const auto checksum = Checksum(key);
  if (!std::equal(checksum.begin(), checksum.end(),
                  bytes->begin() + kSyncKeyBytes)) {
    return std::nullopt;
  }
  return key;
}

std::string EncodeStoredSyncKey(const StoredSyncKey& stored) {
  return base::StrCat(
      {kStoredPrefix,
       stored.role == SyncKeyRole::kCreated ? kCreated : kJoined,
       SyncKeyToPassphrase(stored.key)});
}

std::optional<StoredSyncKey> DecodeStoredSyncKey(std::string_view secret) {
  if (!secret.starts_with(kStoredPrefix)) {
    return std::nullopt;
  }
  secret.remove_prefix(kStoredPrefix.size());
  StoredSyncKey stored;
  if (secret.starts_with(kCreated)) {
    stored.role = SyncKeyRole::kCreated;
    secret.remove_prefix(kCreated.size());
  } else if (secret.starts_with(kJoined)) {
    stored.role = SyncKeyRole::kJoined;
    secret.remove_prefix(kJoined.size());
  } else {
    return std::nullopt;
  }
  std::optional<SyncKey> key = KeyFromHex(secret);
  if (!key) {
    return std::nullopt;
  }
  stored.key = *key;
  return stored;
}

}  // namespace magican::sync
