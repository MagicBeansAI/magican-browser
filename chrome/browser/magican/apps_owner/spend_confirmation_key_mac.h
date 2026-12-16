// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_SPEND_CONFIRMATION_KEY_MAC_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_SPEND_CONFIRMATION_KEY_MAC_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "base/functional/function_ref.h"
#include "base/time/time.h"
#include "base/types/expected.h"

namespace magican::apps_owner {

enum class SpendConfirmationKeyError {
  kUnavailable,
  kKeyChanged,
  kChallengeExpired,
  kChallengeMismatch,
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
EnrollSpendConfirmationKeyForThisMac(bool allow_device_password = false);

struct SpendPaymentPayee {
  std::string payee_id;
  std::string display_name;
  uint32_t amount_scale = 0;
  bool read_from_page = false;
  bool operator==(const SpendPaymentPayee&) const = default;
};

bool IsValidSpendPaymentPayee(const SpendPaymentPayee& payee);
std::string FormatSpendPaymentAmount(uint64_t amount_minor,
                                     std::string_view currency,
                                     uint32_t scale);

// The browser obtains these from the admitted owner, the enrolled key, and
// the particular approval presented for review. They are not renderer inputs.
struct SpendConfirmationBinding {
  std::string_view principal;
  std::string_view workspace;
  std::string_view device_id;
  std::string_view enrolled_key_id;
  std::string_view approval_id;
  std::string_view plan_hash;
  std::string_view step_id;
  std::optional<std::string_view> execution_id;
  std::optional<std::string_view> capture_id;
  uint64_t reviewed_amount_minor;
  std::string_view reviewed_currency;
  base::Time expires_at;
  std::optional<SpendPaymentPayee> payment = std::nullopt;
};

namespace internal {
// Verifies the binding and derives the prompt without using the Keychain.
base::expected<std::string, SpendConfirmationKeyError> SpendConfirmationReason(
    base::span<const uint8_t> challenge,
    const SpendConfirmationBinding& binding,
    base::Time now);
}  // namespace internal

// Call only for a current native gesture on the admitted owner transport. The
// signer checks the canonical challenge against the reviewed approval and
// derives the system prompt from those exact signed terms. Page payments
// authenticate on a fresh context and dismiss the prompt when the caller's
// document or authority retires. Call from a MayBlock worker that allows base
// synchronization primitives. The DER ECDSA signature stays native.
base::expected<std::vector<uint8_t>, SpendConfirmationKeyError>
SignSpendConfirmationForThisMac(base::span<const uint8_t> challenge,
                                const SpendConfirmationBinding& binding,
                                base::FunctionRef<bool()> still_current);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_SPEND_CONFIRMATION_KEY_MAC_H_
