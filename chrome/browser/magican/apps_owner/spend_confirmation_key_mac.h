// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_SPEND_CONFIRMATION_KEY_MAC_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_SPEND_CONFIRMATION_KEY_MAC_H_

#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "base/time/time.h"
#include "base/types/expected.h"

namespace magican::apps_owner {

enum class SpendConfirmationKeyError {
  kUnavailable,
  kKeyChanged,
  kChallengeExpired,
  kRefused,
};

struct SpendConfirmationPublicKey {
  // The lowercase hex SHA-256 of the uncompressed SEC 1 P-256 public point.
  std::string id;
  // Standard base64 of canonical X.509 SubjectPublicKeyInfo DER (ES256).
  std::string public_key_spki;
};

// Browser-process keychain operations. Call on a sequenced MayBlock worker.
// Only the enrollment flow may create a key. Signing must use the key ID
// returned for a current challenge by the authenticated approval owner.
base::expected<SpendConfirmationPublicKey, SpendConfirmationKeyError>
EnrollSpendConfirmationKeyForThisMac();

// The caller must already have checked the native gesture, owner scope, and
// exact engine challenge. It supplies locally formatted amount and currency
// in the authentication reason. The key does not accept password or Watch
// authentication, and the signature (DER ECDSA P-256 SHA-256) never goes to
// the renderer.
base::expected<std::vector<uint8_t>, SpendConfirmationKeyError>
SignSpendConfirmationForThisMac(std::string_view enrolled_key_id,
                                base::span<const uint8_t> challenge,
                                std::string_view authentication_reason,
                                base::Time expires_at);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_SPEND_CONFIRMATION_KEY_MAC_H_
