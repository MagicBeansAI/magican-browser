// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/client_identity.h"

#include <algorithm>
#include <utility>

namespace magican::automation {

namespace {

struct SignedClient {
  std::string_view signing_identifier;
  std::string_view client;
};

// Each identifier must also carry the browser's Team ID (the check is in
// peer_verifier_mac.cc), so a self-signed binary named like ours is refused.
constexpr SignedClient kSignedClients[] = {
    // Magician's daemon, signed as magician/scripts/replace-debug-bin.sh:28
    // signs magician.bin. It also runs MagicVault's secure fill
    // (magician_v2/execution/primitive_dispatch/browser/secure_prompt_fill.rs),
    // so it may say hello as either client.
    {"com.magicbeans.magician", "magician"},
    {"com.magicbeans.magician", "magicvault"},
    // agent-browser's executable, signed with this identifier and our Team
    // ID (P1 exit G3, C1 decision 2 Dec 00:10; the skillshub Makefile signs
    // it, X2).
    {"ai.magicbeans.magican.agent-browser", "agent-browser"},
};

}  // namespace

bool IsEdgeLane(std::string_view lane) {
  return lane.size() > kEdgeLanePrefix.size() &&
         lane.starts_with(kEdgeLanePrefix);
}

// static
PeerIdentity PeerIdentity::Unverified() {
  return PeerIdentity();
}

// static
PeerIdentity PeerIdentity::Verified(std::string signing_identifier) {
  PeerIdentity identity;
  identity.verified = true;
  identity.signing_identifier = std::move(signing_identifier);
  return identity;
}

// static
PeerIdentity PeerIdentity::SupervisorChannel() {
  PeerIdentity identity = Verified("com.magicbeans.magician");
  identity.supervisor_channel = true;
  return identity;
}

// static
PeerIdentity PeerIdentity::Internal(InternalRole role) {
  PeerIdentity identity;
  identity.internal_role = role;
  return identity;
}

std::vector<std::string> AdmittedSigningIdentifiers() {
  std::vector<std::string> identifiers;
  for (const SignedClient& entry : kSignedClients) {
    std::string identifier(entry.signing_identifier);
    if (!std::ranges::contains(identifiers, identifier)) {
      identifiers.push_back(std::move(identifier));
    }
  }
  return identifiers;
}

bool MayClaimClient(const PeerIdentity& peer, std::string_view client) {
  switch (peer.internal_role) {
    case InternalRole::kEdgeControl:
      return client == "magician";
    case InternalRole::kEdgeWorker:
      return client == "agent-browser";
    case InternalRole::kNone:
      break;
  }
  if (peer.supervisor_channel) {
    return client == "magician";
  }
  if (!peer.verified) {
    return true;
  }
  for (const SignedClient& entry : kSignedClients) {
    if (entry.signing_identifier == peer.signing_identifier &&
        entry.client == client) {
      return true;
    }
  }
  return false;
}

}  // namespace magican::automation
