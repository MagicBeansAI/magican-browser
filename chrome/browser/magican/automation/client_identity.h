// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_CLIENT_IDENTITY_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_CLIENT_IDENTITY_H_

#include <string>
#include <string_view>
#include <vector>

// Who a browser.sock peer is, and which hello clients it may claim. Lane
// authority option B (plans/work/out/proposal-C2-lane-authority.md, approved
// by the user): the socket checks the peer's code signature, and the hello's
// `client` must match the signed identity.
namespace magican::automation {

// A connection the browser opens to itself (Gap 5: native remote browser
// control, plans/work/out/design-X1-gap5-edge-lane.md). The server assigns
// the role when it creates the socket pair; no peer can claim one, and the
// public socket's admission and peer checks never produce one.
enum class InternalRole {
  kNone,
  // The Edge worker's private control connection: Magican.grantLane,
  // closeLane and revokeLane, and only for Edge lanes it granted itself.
  kEdgeControl,
  // The Edge worker's private scoped connection: one Edge lane, under
  // exactly the policy a local lane gets.
  kEdgeWorker,
};

// Lanes the Edge worker grants carry this prefix and a random suffix. Only a
// kEdgeControl connection grants them, and only a kEdgeWorker connection
// says hello on them.
inline constexpr std::string_view kEdgeLanePrefix = "magican-edge:";
bool IsEdgeLane(std::string_view lane);

// What the socket learned about a connected peer before its hello.
struct PeerIdentity {
  // Unverified: any claim is accepted. Only with the developer escape
  // (automation_service.h, kAllowUnverifiedPeersSwitch) in a non-official
  // build; never the default.
  static PeerIdentity Unverified();
  // Verified: the peer's code signature carries the browser's Team ID and
  // `signing_identifier`, one of AdmittedSigningIdentifiers().
  static PeerIdentity Verified(std::string signing_identifier);
  // Internal: one of the browser's own private endpoints
  // (AutomationServer::OpenPrivateEndpoint). Not verified in the code
  // signature sense, so it confers no observe authority.
  static PeerIdentity Internal(InternalRole role);
  // The supervisor's control channel (P5-headless, Opus r1 mitigation A):
  // one end of a socket pair Magician, the browser's parent, passed at spawn
  // (kControlFdSwitch). Verified as Magician's daemon, since only the parent
  // held the other end, and it may claim only the lane-less `magician`
  // control client.
  static PeerIdentity SupervisorChannel();

  bool verified = false;
  bool supervisor_channel = false;
  std::string signing_identifier;
  InternalRole internal_role = InternalRole::kNone;
};

// The signing identifiers browser.sock admits, each required to be signed by
// the browser's own Team ID.
std::vector<std::string> AdmittedSigningIdentifiers();

// Whether `peer` may say hello as `client`. An internal peer may claim only
// the client its role stands for (kEdgeControl "magician", kEdgeWorker
// "agent-browser"). An unverified peer may claim any client; a verified one
// only the clients its signing identifier stands for.
bool MayClaimClient(const PeerIdentity& peer, std::string_view client);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_CLIENT_IDENTITY_H_
