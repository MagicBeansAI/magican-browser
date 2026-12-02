// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/peer_verifier.h"

#include "base/logging.h"
#include "build/build_config.h"

namespace magican::automation {

namespace {

// The developer escape: same-uid peers are trusted on their word, as before
// option B.
class UnverifiedPeerVerifier : public PeerVerifier {
 public:
  std::optional<PeerIdentity> Check(int fd) const override {
    return PeerIdentity::Unverified();
  }
};

}  // namespace

// static
std::unique_ptr<PeerVerifier> PeerVerifier::Create(bool allow_unverified) {
#if defined(OFFICIAL_BUILD)
  // Belt and braces: the switch is not even read in official builds.
  allow_unverified = false;
#endif
  if (allow_unverified) {
    LOG(WARNING) << "magican automation: peers are NOT verified (developer "
                    "escape); any process of this user may drive the browser";
    return std::make_unique<UnverifiedPeerVerifier>();
  }
  std::unique_ptr<PeerVerifier> verifier = CreateSignedPeerVerifier();
  if (!verifier) {
#if BUILDFLAG(IS_LINUX)
    LOG(ERROR) << "magican automation: no admitted client binary is "
                  "installed root-owned and read-only, so no peer could be "
                  "verified; browser.sock stays off";
#else
    LOG(ERROR) << "magican automation: this browser is not signed with a "
                  "Team ID, so it cannot verify peers; browser.sock stays off";
#endif
  }
  return verifier;
}

#if !BUILDFLAG(IS_MAC) && !BUILDFLAG(IS_LINUX)
std::unique_ptr<PeerVerifier> CreateSignedPeerVerifier() {
  // No peer check here: only the developer escape opens the socket.
  return nullptr;
}
#endif

}  // namespace magican::automation
