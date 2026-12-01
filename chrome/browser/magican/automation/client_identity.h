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

// What the socket learned about a connected peer before its hello.
struct PeerIdentity {
  // Unverified: any claim is accepted. Only with the developer escape
  // (automation_service.h, kAllowUnverifiedPeersSwitch) in a non-official
  // build; never the default.
  static PeerIdentity Unverified();
  // Verified: the peer's code signature carries the browser's Team ID and
  // `signing_identifier`, one of AdmittedSigningIdentifiers().
  static PeerIdentity Verified(std::string signing_identifier);

  bool verified = false;
  std::string signing_identifier;
};

// The signing identifiers browser.sock admits, each required to be signed by
// the browser's own Team ID.
std::vector<std::string> AdmittedSigningIdentifiers();

// Whether `peer` may say hello as `client`. An unverified peer may claim any
// client; a verified one only the clients its signing identifier stands for.
bool MayClaimClient(const PeerIdentity& peer, std::string_view client);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_CLIENT_IDENTITY_H_
