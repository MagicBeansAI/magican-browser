// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/linux_peer_admitted.h"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include "chrome/browser/magican/automation/client_identity.h"
#include "chrome/browser/magican/common/linux_peer_rules.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::automation {
namespace {

using linux_peer::AdmittedBinary;
using linux_peer::FileId;

TEST(MagicanAutomationLinuxPeerTest, EveryAdmittedPathIsNormalized) {
  for (const AdmittedBinary& binary : kLinuxAdmittedBinaries) {
    EXPECT_FALSE(linux_peer::PathPrefixes(binary.path).empty())
        << binary.path;
  }
}

TEST(MagicanAutomationLinuxPeerTest, AdmittedIdentifiersMatchClientIdentity) {
  const std::vector<std::string> identifiers = AdmittedSigningIdentifiers();
  for (const AdmittedBinary& binary : kLinuxAdmittedBinaries) {
    EXPECT_TRUE(std::ranges::contains(identifiers,
                                      std::string(binary.signing_identifier)))
        << binary.signing_identifier;
  }
  // The path decides which clients a peer may claim.
  const PeerIdentity magician = PeerIdentity::Verified(
      std::string(kLinuxAdmittedBinaries[0].signing_identifier));
  const PeerIdentity agent_browser = PeerIdentity::Verified(
      std::string(kLinuxAdmittedBinaries[1].signing_identifier));
  EXPECT_TRUE(MayClaimClient(magician, "magician"));
  EXPECT_TRUE(MayClaimClient(agent_browser, "agent-browser"));
  EXPECT_FALSE(MayClaimClient(agent_browser, "magician"));
}

TEST(MagicanAutomationLinuxPeerTest, MatchAdmittedComparesDeviceAndInode) {
  const FileId magician{1, 100};
  const FileId agent_browser{1, 200};
  const std::vector<std::optional<FileId>> trusted = {magician, agent_browser};
  EXPECT_EQ(linux_peer::MatchAdmitted(magician, kLinuxAdmittedBinaries,
                                      trusted),
            kLinuxAdmittedBinaries[0].signing_identifier);
  EXPECT_EQ(linux_peer::MatchAdmitted(agent_browser, kLinuxAdmittedBinaries,
                                      trusted),
            kLinuxAdmittedBinaries[1].signing_identifier);
}

}  // namespace
}  // namespace magican::automation
