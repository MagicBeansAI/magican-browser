// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_STATUS_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_STATUS_H_

#include <stdint.h>

#include <optional>
#include <string_view>

#include "base/containers/span.h"

namespace magican::apps_owner {

struct MacosPairingStatusBinding {
  std::string_view setup_id;
  uint64_t generation;
  std::string_view key_id;
  std::string_view proposal_digest;
  std::optional<std::string_view> approval_digest;
  std::optional<std::string_view> finalization_digest;
};

// Verify status against an already authenticated pending proposal or active
// approval and finalization. Revocation tombstones have a separate identity
// check because they no longer retain a signing key.
bool VerifyMacosPairingStatus(std::string_view body,
                              const MacosPairingStatusBinding& binding,
                              base::span<const uint8_t, 32> key,
                              int64_t now_ms);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_STATUS_H_
