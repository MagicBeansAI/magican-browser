// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// The Linux peer check of browser.sock (P5-headless S2,
// plans/work/out/design-C2-p5-headless-shell.md §2.4). The check itself is
// the shared //chrome/browser/magican/common:linux_peer verifier; see
// common/linux_peer_verifier.cc for what it admits and the residual.

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "chrome/browser/magican/automation/client_identity.h"
#include "chrome/browser/magican/automation/linux_peer_admitted.h"
#include "chrome/browser/magican/automation/peer_verifier.h"
#include "chrome/browser/magican/common/linux_peer_verifier.h"

namespace magican::automation {

namespace {

class LinuxPeerVerifier : public PeerVerifier {
 public:
  explicit LinuxPeerVerifier(std::unique_ptr<linux_peer::Verifier> verifier)
      : verifier_(std::move(verifier)) {}

  std::optional<PeerIdentity> Check(int fd) const override {
    std::optional<std::string_view> identifier = verifier_->Check(fd);
    if (!identifier) {
      return std::nullopt;
    }
    return PeerIdentity::Verified(std::string(*identifier));
  }

 private:
  const std::unique_ptr<linux_peer::Verifier> verifier_;
};

}  // namespace

std::unique_ptr<PeerVerifier> CreateSignedPeerVerifier() {
  std::unique_ptr<linux_peer::Verifier> verifier =
      linux_peer::Verifier::Create(kLinuxAdmittedBinaries,
                                   "magican automation");
  if (!verifier) {
    return nullptr;
  }
  return std::make_unique<LinuxPeerVerifier>(std::move(verifier));
}

}  // namespace magican::automation
