// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_REPLAY_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_REPLAY_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/types/expected.h"

namespace magican::apps_owner {

class OwnerStore;

enum class ReplayError {
  kInvalidPermit,
  kInvalidJournal,
  kReplayOrCapacity,
  kStorage,
};

// The typed action's signature and current epoch must already be verified.
struct VerifiedMacosNonce {
  uint64_t epoch;
  std::string_view nonce;
  int64_t expires_at_ms;
};

// The browser and Desktop share this journal. The clock and epoch fields
// are canonical decimal strings so either runtime preserves all 64 bits.
base::expected<std::string, ReplayError> AppendMacosNonce(
    std::optional<std::string_view> journal,
    VerifiedMacosNonce permit,
    int64_t now_ms);

// Called on the owner's blocking sequence. A successful durable reservation
// precedes CuaDriver dispatch, including dispatch that later fails.
base::expected<void, ReplayError> ConsumeMacosNonce(const OwnerStore& owner,
                                                    VerifiedMacosNonce permit,
                                                    int64_t now_ms);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_REPLAY_H_
