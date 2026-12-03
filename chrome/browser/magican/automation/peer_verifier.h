// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_PEER_VERIFIER_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_PEER_VERIFIER_H_

#include <memory>
#include <optional>

#include "chrome/browser/magican/automation/client_identity.h"

namespace magican::automation {

// Decides, before any byte is read, whether a browser.sock peer may talk to
// the browser and who it is (lane authority option B,
// plans/work/out/proposal-C2-lane-authority.md). Immutable once created, so
// the accept thread may use it.
class PeerVerifier {
 public:
  // With `allow_unverified` (the developer escape; the caller never sets it
  // in official builds) every same-uid peer is admitted unverified. Without
  // it, on macOS peers must be signed with the browser's own Team ID and one
  // of AdmittedSigningIdentifiers(); on Linux their running executable must
  // be one of kLinuxAdmittedBinaries (linux_peer_admitted.h), root-owned
  // and read-only (the shared common/linux_peer_verifier.h). Null if this browser cannot check that (an
  // unsigned or ad-hoc signed macOS browser, a Linux kernel without
  // SO_PEERPIDFD or an admitted binary missing or writable by others, or
  // another platform), in which case the socket must stay off.
  static std::unique_ptr<PeerVerifier> Create(bool allow_unverified);

  virtual ~PeerVerifier() = default;

  // Runs on the accept thread for a connected socket of the browser's uid.
  // std::nullopt: close the connection unanswered.
  virtual std::optional<PeerIdentity> Check(int fd) const = 0;
};

// The signature-checking verifier, or null when this build cannot verify
// peers. Platform-specific.
std::unique_ptr<PeerVerifier> CreateSignedPeerVerifier();

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_PEER_VERIFIER_H_
