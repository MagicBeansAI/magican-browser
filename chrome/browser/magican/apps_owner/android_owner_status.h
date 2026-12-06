// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_OWNER_STATUS_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_OWNER_STATUS_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/values.h"

namespace magican::apps_owner {

class DesktopIdentityKey;
class OwnerStore;

struct AndroidOwnerStatusChallenge {
  std::string challenge_nonce;
  std::string desktop_identity_digest;
  uint64_t known_owner_generation;
  std::optional<std::string> known_latest_receipt_digest;
  int64_t issued_at_ms;
  int64_t expires_at_ms;
};

struct AndroidOwnerHighWater {
  uint64_t generation;
  std::optional<std::string> latest_receipt_digest;
};

std::optional<AndroidOwnerStatusChallenge> ParseAndroidOwnerStatusChallenge(
    std::string_view body);

// Accept only the high-water point from the already verified and recovered
// authority document. A status reply cannot carry any per-device records.
std::optional<std::string> SignAndroidOwnerStatus(
    const AndroidOwnerStatusChallenge& challenge,
    const AndroidOwnerHighWater& high_water,
    const DesktopIdentityKey& identity,
    int64_t now_ms);

// Resolve and recover the selected owner's authenticated authority point on
// its blocking sequence before returning a record-free signed status.
std::optional<std::string> ReadAndroidOwnerStatus(const OwnerStore& owner,
                                                  std::string_view body);

// The trusted This Mac surface reads the same authenticated head without
// issuing a signed engine receipt or granting Keychain interaction.
base::DictValue ReadAndroidAuthoritySettings();

namespace internal {

std::optional<std::string> AndroidOwnerStatusSigningBytes(
    const AndroidOwnerStatusChallenge& challenge,
    const AndroidOwnerHighWater& high_water,
    std::string_view expected_identity,
    std::string_view identity_key_id,
    int64_t now_ms);

}  // namespace internal
}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_OWNER_STATUS_H_
