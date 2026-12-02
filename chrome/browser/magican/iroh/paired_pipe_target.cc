// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/iroh/paired_pipe_target.h"

#include <cstddef>
#include <string>
#include <utility>

#include "base/uuid.h"
#include "net/base/ip_address.h"
#include "net/base/ip_endpoint.h"
#include "net/base/url_util.h"
#include "url/gurl.h"

namespace magican::iroh {

base::expected<PipeTarget, PipeReachError> TargetForPairedReach(
    const base::DictValue& reach,
    const PipePairingPin& pairing) {
  const auto* server_id = reach.FindString("server_id");
  if (reach.FindInt("version") != 1 || !server_id ||
      !base::Uuid::ParseLowercase(*server_id).is_valid()) {
    return base::unexpected(PipeReachError::kInvalidReach);
  }
  if (*server_id != pairing.server_id || pairing.local_peer_key.empty() ||
      pairing.server_node_id.empty()) {
    return base::unexpected(PipeReachError::kPairingMismatch);
  }
  const auto* status = reach.FindString("peer_status");
  if (!status) {
    return base::unexpected(PipeReachError::kInvalidReach);
  }
  if (*status != "available") {
    return base::unexpected(PipeReachError::kUnavailable);
  }
  const auto* peer = reach.FindDict("peer");
  if (!peer) {
    return base::unexpected(PipeReachError::kInvalidReach);
  }
  const auto* node_id = peer->FindString("node_id");
  if (!node_id || *node_id != pairing.server_node_id) {
    return base::unexpected(PipeReachError::kPairingMismatch);
  }
  const auto* direct = peer->FindList("direct_addrs");
  const auto* relays = peer->FindList("relay_urls");
  constexpr size_t kMaxDirect = 16;
  constexpr size_t kMaxRelays = 8;
  if (!direct || !relays || direct->size() > kMaxDirect ||
      relays->size() > kMaxRelays) {
    return base::unexpected(PipeReachError::kInvalidReach);
  }

  PipeTarget target;
  target.server_id = *server_id;
  target.peer_node_id = *node_id;
  target.paired_local_key = pairing.local_peer_key;
  for (const auto& item : *direct) {
    const auto* address = item.GetIfString();
    std::string host;
    int port = 0;
    net::IPAddress ip;
    if (address && address->size() <= 64 &&
        net::ParseHostAndPort(*address, &host, &port) && port > 0 &&
        ip.AssignFromIPLiteral(host) && !ip.IsZero() && !ip.IsMulticast()) {
      target.direct.push_back(
          net::IPEndPoint(ip, static_cast<uint16_t>(port)).ToString());
    }
  }
  for (const auto& item : *relays) {
    const auto* address = item.GetIfString();
    if (!address || address->size() > 2048) {
      continue;
    }
    const GURL relay(*address);
    if (relay.is_valid() && relay.SchemeIs("https") && relay.has_host() &&
        !relay.has_username() && !relay.has_password() && !relay.has_query() &&
        !relay.has_ref()) {
      target.relays.push_back(relay.spec());
    }
  }
  if (target.direct.empty() && target.relays.empty()) {
    return base::unexpected(PipeReachError::kUnavailable);
  }
  return target;
}

}  // namespace magican::iroh
