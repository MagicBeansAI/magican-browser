// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_IROH_PAIRED_PIPE_TARGET_H_
#define CHROME_BROWSER_MAGICAN_IROH_PAIRED_PIPE_TARGET_H_

#include <string>

#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/iroh/pipe_supervisor.h"

namespace magican::iroh {

// Stable keys from verified enrollment, stored with the native pairing.
struct PipePairingPin {
  std::string server_id;
  std::string server_node_id;
  std::string local_peer_key;
};

enum class PipeReachError {
  kInvalidReach,
  kUnavailable,
  kPairingMismatch,
};

// The caller supplies the authenticated reach member for this pairing and
// calls this only for an explicit iroh selection. Re-discovery can refresh
// addresses for the pinned node. A changed server or node requires re-pairing.
base::expected<PipeTarget, PipeReachError> TargetForPairedReach(
    const base::DictValue& reach,
    const PipePairingPin& pairing);

}  // namespace magican::iroh

#endif  // CHROME_BROWSER_MAGICAN_IROH_PAIRED_PIPE_TARGET_H_
