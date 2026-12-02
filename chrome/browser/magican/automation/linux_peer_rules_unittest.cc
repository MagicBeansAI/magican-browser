// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/linux_peer_rules.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "chrome/browser/magican/automation/client_identity.h"
#include "testing/gmock/include/gmock/gmock.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::automation::linux_peer {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;

NodeInfo Directory(uint32_t uid, uint32_t permissions) {
  NodeInfo node;
  node.uid = uid;
  node.permissions = permissions;
  node.is_directory = true;
  return node;
}

NodeInfo RegularFile(uint32_t uid, uint32_t permissions) {
  NodeInfo node;
  node.uid = uid;
  node.permissions = permissions;
  node.is_regular_file = true;
  return node;
}

TEST(MagicanLinuxPeerRulesTest, RootOwnedReadOnlyNodesAreTrusted) {
  EXPECT_TRUE(IsTrustedNode(Directory(0, 0755), /*is_last=*/false));
  EXPECT_TRUE(IsTrustedNode(RegularFile(0, 0755), /*is_last=*/true));
  EXPECT_TRUE(IsTrustedNode(RegularFile(0, 0500), /*is_last=*/true));
}

TEST(MagicanLinuxPeerRulesTest, NodesOthersCouldChangeAreNot) {
  // Owned by the service user, as /app is in the image today.
  EXPECT_FALSE(IsTrustedNode(Directory(999, 0755), false));
  EXPECT_FALSE(IsTrustedNode(RegularFile(999, 0755), true));
  // Group or other write, including a sticky /tmp-like directory.
  EXPECT_FALSE(IsTrustedNode(Directory(0, 0775), false));
  EXPECT_FALSE(IsTrustedNode(Directory(0, 01777), false));
  EXPECT_FALSE(IsTrustedNode(RegularFile(0, 0757), true));
  EXPECT_FALSE(IsTrustedNode(RegularFile(0, 0775), true));
}

TEST(MagicanLinuxPeerRulesTest, NodeKindsMustFitTheirPlace) {
  EXPECT_FALSE(IsTrustedNode(RegularFile(0, 0755), /*is_last=*/false));
  EXPECT_FALSE(IsTrustedNode(Directory(0, 0755), /*is_last=*/true));
  NodeInfo link = RegularFile(0, 0777);
  link.is_regular_file = false;
  link.is_symlink = true;
  EXPECT_FALSE(IsTrustedNode(link, true));
  link.permissions = 0755;
  EXPECT_FALSE(IsTrustedNode(link, false));
}

TEST(MagicanLinuxPeerRulesTest, PathPrefixesWalkFromTheRoot) {
  EXPECT_THAT(PathPrefixes("/opt/magician/bin/magician"),
              ElementsAre("/", "/opt", "/opt/magician", "/opt/magician/bin",
                          "/opt/magician/bin/magician"));
  EXPECT_THAT(PathPrefixes("/a"), ElementsAre("/", "/a"));
}

TEST(MagicanLinuxPeerRulesTest, PathPrefixesRefuseUnnormalizedPaths) {
  EXPECT_THAT(PathPrefixes(""), IsEmpty());
  EXPECT_THAT(PathPrefixes("/"), IsEmpty());
  EXPECT_THAT(PathPrefixes("opt/magician"), IsEmpty());
  EXPECT_THAT(PathPrefixes("/opt/magician/"), IsEmpty());
  EXPECT_THAT(PathPrefixes("/opt//magician"), IsEmpty());
  EXPECT_THAT(PathPrefixes("/opt/./magician"), IsEmpty());
  EXPECT_THAT(PathPrefixes("/opt/../tmp/magician"), IsEmpty());
}

TEST(MagicanLinuxPeerRulesTest, EveryAdmittedPathIsNormalized) {
  for (const AdmittedBinary& binary : kAdmittedBinaries) {
    EXPECT_FALSE(PathPrefixes(binary.path).empty()) << binary.path;
  }
}

TEST(MagicanLinuxPeerRulesTest, AdmittedIdentifiersMatchClientIdentity) {
  const std::vector<std::string> identifiers = AdmittedSigningIdentifiers();
  for (const AdmittedBinary& binary : kAdmittedBinaries) {
    EXPECT_TRUE(std::ranges::contains(identifiers,
                                      std::string(binary.signing_identifier)))
        << binary.signing_identifier;
  }
  // The path decides which clients a peer may claim.
  const PeerIdentity magician = PeerIdentity::Verified(
      std::string(kAdmittedBinaries[0].signing_identifier));
  const PeerIdentity agent_browser = PeerIdentity::Verified(
      std::string(kAdmittedBinaries[1].signing_identifier));
  EXPECT_TRUE(MayClaimClient(magician, "magician"));
  EXPECT_TRUE(MayClaimClient(agent_browser, "agent-browser"));
  EXPECT_FALSE(MayClaimClient(agent_browser, "magician"));
}

TEST(MagicanLinuxPeerRulesTest, LoaderOverridesAreFound) {
  using namespace std::string_view_literals;
  EXPECT_TRUE(EnvironHasLoaderOverride("LD_PRELOAD=/tmp/x.so\0"sv));
  EXPECT_TRUE(EnvironHasLoaderOverride("HOME=/data\0LD_LIBRARY_PATH=/tmp\0"sv));
  EXPECT_TRUE(EnvironHasLoaderOverride("A=1\0LD_AUDIT=/tmp/a.so"sv));
  EXPECT_TRUE(EnvironHasLoaderOverride("LD_PRELOAD="sv));
  EXPECT_TRUE(EnvironHasLoaderOverride("LD_PRELOAD\0"sv));
}

TEST(MagicanLinuxPeerRulesTest, OrdinaryEnvironmentsPass) {
  using namespace std::string_view_literals;
  EXPECT_FALSE(EnvironHasLoaderOverride(""sv));
  EXPECT_FALSE(EnvironHasLoaderOverride("\0\0"sv));
  EXPECT_FALSE(EnvironHasLoaderOverride("HOME=/data\0PATH=/usr/bin\0"sv));
  // Only the exact names, at the start of an entry.
  EXPECT_FALSE(EnvironHasLoaderOverride("MY_LD_PRELOAD=x\0"sv));
  EXPECT_FALSE(EnvironHasLoaderOverride("LD_PRELOADX=x\0"sv));
  EXPECT_FALSE(EnvironHasLoaderOverride("NOTE=LD_PRELOAD=x\0"sv));
}

TEST(MagicanLinuxPeerRulesTest, PtraceScopeMustRestrict) {
  EXPECT_TRUE(PtraceScopeIsRestricted("1\n"));
  EXPECT_TRUE(PtraceScopeIsRestricted("2\n"));
  EXPECT_TRUE(PtraceScopeIsRestricted("3"));
  EXPECT_FALSE(PtraceScopeIsRestricted("0\n"));
  EXPECT_FALSE(PtraceScopeIsRestricted(""));
  EXPECT_FALSE(PtraceScopeIsRestricted("\n"));
  EXPECT_FALSE(PtraceScopeIsRestricted("4\n"));
  EXPECT_FALSE(PtraceScopeIsRestricted("1\n\n"));
  EXPECT_FALSE(PtraceScopeIsRestricted(" 1"));
}

TEST(MagicanLinuxPeerRulesTest, MatchAdmittedComparesDeviceAndInode) {
  const FileId magician{1, 100};
  const FileId agent_browser{1, 200};
  const std::vector<std::optional<FileId>> trusted = {magician, agent_browser};
  EXPECT_EQ(MatchAdmitted(magician, trusted),
            kAdmittedBinaries[0].signing_identifier);
  EXPECT_EQ(MatchAdmitted(agent_browser, trusted),
            kAdmittedBinaries[1].signing_identifier);
  // Same inode on another device is another file.
  EXPECT_EQ(MatchAdmitted(FileId{2, 100}, trusted), std::nullopt);
  EXPECT_EQ(MatchAdmitted(FileId{1, 300}, trusted), std::nullopt);
}

TEST(MagicanLinuxPeerRulesTest, UntrustedBinariesMatchNothing) {
  const FileId magician{1, 100};
  EXPECT_EQ(MatchAdmitted(magician, {std::nullopt, std::nullopt}),
            std::nullopt);
  EXPECT_EQ(MatchAdmitted(magician, {}), std::nullopt);
  // A trusted agent-browser does not admit an untrusted magician.
  EXPECT_EQ(MatchAdmitted(magician, {std::nullopt, FileId{1, 200}}),
            std::nullopt);
}

}  // namespace
}  // namespace magican::automation::linux_peer
