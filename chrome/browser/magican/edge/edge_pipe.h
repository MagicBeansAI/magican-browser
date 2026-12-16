// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EDGE_EDGE_PIPE_H_
#define CHROME_BROWSER_MAGICAN_EDGE_EDGE_PIPE_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/memory/raw_ref.h"
#include "base/values.h"
#include "chrome/browser/magican/iroh/paired_pipe_target.h"
#include "url/gurl.h"

namespace magican::edge {

struct EdgePairingKey {
  EdgePairingKey(const GURL& origin,
                 std::string_view workspace,
                 std::string_view device_id,
                 std::string_view bearer)
      : origin(origin),
        workspace(workspace),
        device_id(device_id),
        bearer(bearer) {}

  base::raw_ref<const GURL> origin;
  std::string_view workspace;
  std::string_view device_id;
  std::string_view bearer;
};

struct EdgeRouteAdvertisement {
  std::string server_id;
  bool lan = false;
  bool https = false;
  bool peer = false;
};

// Browser-only parse result. Only the three availability flags leave Edge.
std::optional<EdgeRouteAdvertisement> ParseEdgeRouteAdvertisement(
    std::string_view response,
    const EdgePairingKey& pairing,
    std::string_view pinned_server_id,
    std::string_view pinned_peer_node);

std::optional<iroh::PipeTarget> ParseEdgePairedReach(
    std::string_view response,
    std::string_view local_peer_key,
    const EdgePairingKey& pairing);
base::expected<iroh::PipeTarget, iroh::PipeReachError> ParsePinnedEdgeReach(
    std::string_view response,
    const iroh::PipeTarget& pinned,
    const EdgePairingKey& pairing);
base::DictValue EdgeReachForTarget(const iroh::PipeTarget& target);

// Authenticate the selection with the paired bearer without writing it to
// prefs. The origin-keyed Desktop Keychain schema remains readable.
std::optional<base::DictValue> SealEdgePipeTarget(
    const iroh::PipeTarget& target,
    const EdgePairingKey& pairing);
std::optional<iroh::PipeTarget> OpenEdgePipeTarget(
    const base::DictValue& record,
    const EdgePairingKey& pairing);

// Adds an authenticated browser-owner and principal binding for a scoped
// selection. A copied or edited selection cannot authorize another profile.
std::optional<base::DictValue> SealEdgePipeTargetForOwner(
    const iroh::PipeTarget& target, const EdgePairingKey& pairing,
    std::string_view principal, const base::FilePath& owner);
std::optional<iroh::PipeTarget> OpenEdgePipeTargetForOwner(
    const base::DictValue& record, const EdgePairingKey& pairing,
    std::string_view principal, const base::FilePath& owner);

bool IsPrivatePipeOrigin(const GURL& origin);
bool LeaseMatchesEdgeTarget(const iroh::VerifiedPipeLease& lease,
                            const iroh::PipeTarget& target);

}  // namespace magican::edge

#endif  // CHROME_BROWSER_MAGICAN_EDGE_EDGE_PIPE_H_
