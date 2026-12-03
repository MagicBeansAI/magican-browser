// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_PROPOSAL_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_PROPOSAL_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/containers/span.h"
#include "base/memory/raw_span.h"

namespace magican::apps_owner {

struct MacosPairingPredecessor {
  MacosPairingPredecessor(uint64_t generation,
                          base::span<const uint8_t, 32> signing_key)
      : generation(generation), signing_key(signing_key) {}

  uint64_t generation;
  base::raw_span<const uint8_t> signing_key;
};

struct VerifiedMacosPairingProposal {
  // Canonical legacy store format. Contains the pending pairing key and must
  // only be retained in the private pairing store.
  std::string json;
  std::string digest;
  uint64_t generation;
  int64_t expires_at_ms;
};

// The caller obtains the live attestation, active predecessor and generation
// floor from the leased, verified pairing store. Verification does not grant
// permission to sign actions or replace the active verifier.
std::optional<VerifiedMacosPairingProposal> VerifyMacosPairingProposal(
    std::string_view body,
    std::string_view attestation_digest,
    uint64_t generation_floor,
    std::optional<MacosPairingPredecessor> predecessor,
    int64_t now_ms);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_PROPOSAL_H_
