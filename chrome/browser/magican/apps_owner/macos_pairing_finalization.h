// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_FINALIZATION_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_FINALIZATION_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/containers/span.h"

namespace magican::apps_owner {

class DesktopIdentityKey;

struct MacosApprovedPairing {
  std::string_view setup_id;
  uint64_t generation;
  std::string_view key_id;
  std::string_view scope_binding_ref;
  std::string_view proposal_digest;
  std::string_view approval_digest;
  int64_t approved_at_ms;
  int64_t expires_at_ms;
};

struct VerifiedMacosPairingFinalization {
  std::string json;
  std::string digest;
  std::string owner_profile_digest;
  std::string owner_implementation_digest;
  int64_t finalized_at_ms;
};

// The binding and key must come from the same authenticated pending proposal
// and native approval. Verify at the signed time so recovery can deliver an
// already committed finalization after the setup window closes.
std::optional<VerifiedMacosPairingFinalization> VerifyMacosPairingFinalization(
    std::string_view body,
    const MacosApprovedPairing& binding,
    base::span<const uint8_t, 32> key,
    int64_t now_ms);

// Called after revalidating the staged binary and exact approved application
// snapshot. The controller publishes this receipt only after durable commit.
std::optional<std::string> SignMacosPairingFinalized(
    const VerifiedMacosPairingFinalization& finalization,
    const MacosApprovedPairing& binding,
    base::span<const uint8_t, 32> key,
    const DesktopIdentityKey& identity,
    int64_t now_ms);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_FINALIZATION_H_
