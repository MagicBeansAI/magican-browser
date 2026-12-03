// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_safe_storage_mac.h"

#import <Security/Security.h>

#include <string>
#include <vector>

#include "base/strings/string_number_conversions.h"
#include "crypto/apple/fake_keychain_v2.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace importer {
namespace {

// PBKDF2-HMAC-SHA1("mock_password", "saltysalt", 1003, 16): the key for the
// password FakeKeychainV2 returns.
constexpr char kMockPasswordKeyHex[] = "af0f762aaf6d7d11581b7aa8ce7218de";

// Records which item was asked for.
class RecordingKeychain : public crypto::apple::FakeKeychainV2 {
 public:
  RecordingKeychain() : FakeKeychainV2("test-access-group") {}
  ~RecordingKeychain() override = default;

  base::expected<std::vector<uint8_t>, OSStatus> FindGenericPassword(
      std::string_view service_name,
      std::string_view account_name) override {
    ++find_calls;
    service = std::string(service_name);
    account = std::string(account_name);
    return FakeKeychainV2::FindGenericPassword(service_name, account_name);
  }

  int find_calls = 0;
  std::string service;
  std::string account;
};

TEST(ChromiumSafeStorageMacTest, ReadsExactItemAndDerivesKey) {
  RecordingKeychain keychain;
  auto key =
      ReadChromiumSafeStorageKey(keychain, "Brave Safe Storage", "Brave");
  ASSERT_TRUE(key.has_value());
  std::vector<uint8_t> expected;
  ASSERT_TRUE(base::HexStringToBytes(kMockPasswordKeyHex, &expected));
  EXPECT_EQ(expected,
            std::vector<uint8_t>(key->bytes().begin(), key->bytes().end()));
  EXPECT_EQ(1, keychain.find_calls);
  EXPECT_EQ("Brave Safe Storage", keychain.service);
  EXPECT_EQ("Brave", keychain.account);
  // Read-only: no item is ever added.
  EXPECT_FALSE(keychain.called_add_generic());
  EXPECT_TRUE(keychain.items().empty());
}

TEST(ChromiumSafeStorageMacTest, EveryKeychainOutcome) {
  struct Case {
    OSStatus status;
    SafeStorageKeyStatus expected;
  } cases[] = {
      {errSecUserCanceled, SafeStorageKeyStatus::kDenied},
      {errSecAuthFailed, SafeStorageKeyStatus::kDenied},
      {errSecItemNotFound, SafeStorageKeyStatus::kNotFound},
      {errSecInteractionNotAllowed, SafeStorageKeyStatus::kLocked},
      {errSecNotAvailable, SafeStorageKeyStatus::kError},
      {errSecParam, SafeStorageKeyStatus::kError},
  };
  for (const Case& test_case : cases) {
    RecordingKeychain keychain;
    keychain.set_find_generic_result(test_case.status);
    auto key =
        ReadChromiumSafeStorageKey(keychain, "Chrome Safe Storage", "Chrome");
    ASSERT_FALSE(key.has_value()) << test_case.status;
    EXPECT_EQ(test_case.expected, key.error()) << test_case.status;
    // Not found must never turn into "create one", unlike KeychainPassword.
    EXPECT_FALSE(keychain.called_add_generic()) << test_case.status;
    EXPECT_TRUE(keychain.items().empty()) << test_case.status;
  }
}

TEST(ChromiumSafeStorageMacTest, EmptyNamesAreRejectedWithoutLookup) {
  RecordingKeychain keychain;
  EXPECT_FALSE(ReadChromiumSafeStorageKey(keychain, "", "Chrome").has_value());
  EXPECT_FALSE(ReadChromiumSafeStorageKey(keychain, "Chrome Safe Storage", "")
                   .has_value());
  EXPECT_EQ(0, keychain.find_calls);
}

}  // namespace
}  // namespace importer
