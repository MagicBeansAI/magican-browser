// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_key.h"

#include <cctype>
#include <string>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::sync {
namespace {

SyncKey FixedKey() {
  SyncKey key;
  for (size_t i = 0; i < key.size(); ++i) {
    key[i] = static_cast<uint8_t>(i * 7 + 1);
  }
  return key;
}

TEST(MagicanSyncKeyTest, PassphraseIsLowercaseHex) {
  const std::string passphrase = SyncKeyToPassphrase(FixedKey());
  EXPECT_EQ(passphrase.size(), 64u);
  EXPECT_EQ(passphrase.substr(0, 6), "01080f");
}

TEST(MagicanSyncKeyTest, CodeRoundTripsAndForgivesFormatting) {
  const SyncKey key = FixedKey();
  const std::string code = SyncKeyToCode(key);
  EXPECT_EQ(code.size(), 58u + 14u);
  EXPECT_EQ(code[4], '-');
  EXPECT_EQ(SyncKeyFromCode(code), key);

  std::string loose;
  for (const char c : code) {
    if (c != '-') {
      loose.push_back(static_cast<char>(std::tolower(c)));
    }
    if (c == '-') {
      loose.push_back(' ');
    }
  }
  EXPECT_EQ(SyncKeyFromCode(loose), key);
}

TEST(MagicanSyncKeyTest, CodeChecksumCatchesTypos) {
  std::string code = SyncKeyToCode(FixedKey());
  code[0] = code[0] == 'A' ? 'B' : 'A';
  EXPECT_FALSE(SyncKeyFromCode(code));
  EXPECT_FALSE(SyncKeyFromCode(""));
  EXPECT_FALSE(SyncKeyFromCode("AAAA-0000"));
  EXPECT_FALSE(SyncKeyFromCode(SyncKeyToCode(FixedKey()) + "A"));
}

TEST(MagicanSyncKeyTest, GeneratedKeysDiffer) {
  EXPECT_NE(GenerateSyncKey(), GenerateSyncKey());
}

TEST(MagicanSyncKeyTest, StoredFormRoundTrips) {
  const StoredSyncKey created{FixedKey(), SyncKeyRole::kCreated};
  const std::string secret = EncodeStoredSyncKey(created);
  EXPECT_EQ(secret.rfind("v1:created:", 0), 0u);
  std::optional<StoredSyncKey> decoded = DecodeStoredSyncKey(secret);
  ASSERT_TRUE(decoded);
  EXPECT_EQ(decoded->key, created.key);
  EXPECT_EQ(decoded->role, SyncKeyRole::kCreated);

  decoded = DecodeStoredSyncKey(
      EncodeStoredSyncKey({FixedKey(), SyncKeyRole::kJoined}));
  ASSERT_TRUE(decoded);
  EXPECT_EQ(decoded->role, SyncKeyRole::kJoined);

  EXPECT_FALSE(DecodeStoredSyncKey("v2:created:" + std::string(64, 'a')));
  EXPECT_FALSE(DecodeStoredSyncKey("v1:owned:" + std::string(64, 'a')));
  EXPECT_FALSE(DecodeStoredSyncKey("v1:created:" + std::string(63, 'a')));
  EXPECT_FALSE(DecodeStoredSyncKey("v1:created:" + std::string(64, 'A')));
}

}  // namespace
}  // namespace magican::sync
