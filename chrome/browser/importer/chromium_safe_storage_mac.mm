// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_safe_storage_mac.h"

#import <Security/Security.h>

#include <memory>
#include <vector>

#include "base/command_line.h"
#include "base/dcheck_is_on.h"
#include "base/threading/scoped_blocking_call.h"
#include "components/os_crypt/common/os_crypt_switches.h"
#include "crypto/apple/fake_keychain_v2.h"
#include "crypto/apple/keychain_v2.h"
#include "crypto/secure_util.h"

namespace importer {

SafeStorageKeyStatus SafeStorageKeyStatusFromOSStatus(OSStatus status) {
  switch (status) {
    case errSecUserCanceled:
    case errSecAuthFailed:
      return SafeStorageKeyStatus::kDenied;
    case errSecItemNotFound:
      return SafeStorageKeyStatus::kNotFound;
    case errSecInteractionNotAllowed:
      return SafeStorageKeyStatus::kLocked;
    default:
      return SafeStorageKeyStatus::kError;
  }
}

base::expected<SafeStorageKey, SafeStorageKeyStatus> ReadChromiumSafeStorageKey(
    crypto::apple::KeychainV2& keychain,
    std::string_view service,
    std::string_view account) {
  base::ScopedBlockingCall scoped_blocking_call(FROM_HERE,
                                                base::BlockingType::MAY_BLOCK);
  if (service.empty() || account.empty()) {
    return base::unexpected(SafeStorageKeyStatus::kError);
  }

  // Read-only lookup. Never KeychainPassword::GetPassword(), which adds a
  // random item when none exists. Keychain UI is allowed by default, so macOS
  // shows its prompt, which the user was told to expect; the process-wide
  // interaction setting is left alone.
  base::expected<std::vector<uint8_t>, OSStatus> password =
      keychain.FindGenericPassword(service, account);
  if (!password.has_value()) {
    return base::unexpected(SafeStorageKeyStatusFromOSStatus(password.error()));
  }
  if (password->empty()) {
    return base::unexpected(SafeStorageKeyStatus::kError);
  }

  SafeStorageKey key = DeriveSafeStorageKey(*password);
  crypto::SecureZeroBuffer(*password);
  return key;
}

base::expected<SafeStorageKey, SafeStorageKeyStatus>
ReadChromiumSafeStorageKeyFromDefaultKeychain(std::string_view service,
                                              std::string_view account) {
  if (base::CommandLine::ForCurrentProcess()->HasSwitch(
          os_crypt::switches::kUseMockKeychain)) {
#if !DCHECK_IS_ON()
    // The fake keychain answers any item with a fixed password, which is a
    // guaranteed wrong key for a real profile. Release builds refuse it.
    return base::unexpected(SafeStorageKeyStatus::kError);
#else
    auto fake_keychain =
        std::make_unique<crypto::apple::FakeKeychainV2>("test-access-group");
    return ReadChromiumSafeStorageKey(*fake_keychain, service, account);
#endif
  }
  return ReadChromiumSafeStorageKey(crypto::apple::KeychainV2::GetInstance(),
                                    service, account);
}

}  // namespace importer
