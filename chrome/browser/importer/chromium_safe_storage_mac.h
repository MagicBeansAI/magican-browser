// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_IMPORTER_CHROMIUM_SAFE_STORAGE_MAC_H_
#define CHROME_BROWSER_IMPORTER_CHROMIUM_SAFE_STORAGE_MAC_H_

#include <MacTypes.h>

#include <string_view>

#include "base/types/expected.h"
#include "chrome/browser/importer/chromium_password_decryptor.h"

namespace crypto::apple {
class KeychainV2;
}  // namespace crypto::apple

// Reads another Chromium-family browser's "<X> Safe Storage" keychain item.
//
// Security rules (design section 7):
// - Call only after the user agreed to import passwords from this browser:
//   macOS shows its own prompt for the item, and the user must have been told
//   to expect it. ChromiumPasswordImportSession is the only caller.
// - Read-only: this uses KeychainV2::FindGenericPassword() alone. Never use
//   KeychainPassword::GetPassword(), which *creates* an item when none is
//   found.
// - Only the exact (service, account) pair from the browser registry.
// - The keychain password is cleared right after the key is derived; the key
//   lives only as a SafeStorageKey. Nothing is logged.
// - The process-wide keychain interaction setting is not touched.
namespace importer {

// Maps a FindGenericPassword() failure to the user-facing outcome.
SafeStorageKeyStatus SafeStorageKeyStatusFromOSStatus(OSStatus status);

// Blocking: runs on a worker thread (Apple recommends keeping keychain calls
// off the main thread). macOS may show its access prompt.
base::expected<SafeStorageKey, SafeStorageKeyStatus> ReadChromiumSafeStorageKey(
    crypto::apple::KeychainV2& keychain,
    std::string_view service,
    std::string_view account);

// As above, with the system keychain. Under --use-mock-keychain, builds with
// DCHECKs read a fake one (browser tests never touch the real keychain);
// release builds refuse with kError.
base::expected<SafeStorageKey, SafeStorageKeyStatus>
ReadChromiumSafeStorageKeyFromDefaultKeychain(std::string_view service,
                                              std::string_view account);

}  // namespace importer

#endif  // CHROME_BROWSER_IMPORTER_CHROMIUM_SAFE_STORAGE_MAC_H_
