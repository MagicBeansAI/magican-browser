// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/common/linux_peer_rules.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "testing/gmock/include/gmock/gmock.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::linux_peer {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;

constexpr auto kTwoBinaries =
    std::to_array<AdmittedBinary>({kMagicianBinary, kAgentBrowserBinary});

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

TEST(MagicanLinuxPeerRulesTest, PackagedBinaryPathsAreNormalized) {
  EXPECT_FALSE(PathPrefixes(kMagicianBinary.path).empty());
  EXPECT_FALSE(PathPrefixes(kAgentBrowserBinary.path).empty());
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
  EXPECT_EQ(MatchAdmitted(magician, kTwoBinaries, trusted),
            kMagicianBinary.signing_identifier);
  EXPECT_EQ(MatchAdmitted(agent_browser, kTwoBinaries, trusted),
            kAgentBrowserBinary.signing_identifier);
  // Same inode on another device is another file.
  EXPECT_EQ(MatchAdmitted(FileId{2, 100}, kTwoBinaries, trusted),
            std::nullopt);
  EXPECT_EQ(MatchAdmitted(FileId{1, 300}, kTwoBinaries, trusted),
            std::nullopt);
}

TEST(MagicanLinuxPeerRulesTest, UntrustedBinariesMatchNothing) {
  const FileId magician{1, 100};
  EXPECT_EQ(
      MatchAdmitted(magician, kTwoBinaries, {std::nullopt, std::nullopt}),
      std::nullopt);
  EXPECT_EQ(MatchAdmitted(magician, kTwoBinaries, {}), std::nullopt);
  // A trusted agent-browser does not admit an untrusted magician.
  EXPECT_EQ(
      MatchAdmitted(magician, kTwoBinaries, {std::nullopt, FileId{1, 200}}),
      std::nullopt);
}

TEST(MagicanLinuxPeerRulesTest, OnlyTheOwnersListIsMatched) {
  // A socket that admits Magician alone ignores a trusted id past its list,
  // so agent-browser's file does not pass the credential socket.
  const std::vector<std::optional<FileId>> trusted = {FileId{1, 100},
                                                      FileId{1, 200}};
  const std::array<AdmittedBinary, 1> magician_only = {kMagicianBinary};
  EXPECT_EQ(MatchAdmitted(FileId{1, 100}, magician_only, trusted),
            kMagicianBinary.signing_identifier);
  EXPECT_EQ(MatchAdmitted(FileId{1, 200}, magician_only, trusted),
            std::nullopt);
  EXPECT_EQ(MatchAdmitted(FileId{1, 100}, {}, trusted), std::nullopt);
}

TEST(MagicanLinuxPeerRulesTest, ProcessChecksFailClosed) {
  using namespace std::string_view_literals;
  ProcessFacts facts;
  facts.same_mount_namespace = true;
  facts.same_user_namespace = true;
  facts.environ_block = std::string("HOME=/data\0"sv);
  EXPECT_EQ(ProcessVerdict::kAdmitted, EvaluateProcess(facts));

  ProcessFacts other = facts;
  other.same_user_namespace = false;
  EXPECT_EQ(ProcessVerdict::kOtherNamespace, EvaluateProcess(other));
  other = facts;
  other.same_mount_namespace = false;
  EXPECT_EQ(ProcessVerdict::kOtherNamespace, EvaluateProcess(other));

  ProcessFacts unread = facts;
  unread.same_mount_namespace.reset();
  EXPECT_EQ(ProcessVerdict::kNoNamespace, EvaluateProcess(unread));
  unread = facts;
  unread.environ_block.reset();
  EXPECT_EQ(ProcessVerdict::kLoaderOverride, EvaluateProcess(unread));

  ProcessFacts preload = facts;
  preload.environ_block = std::string("LD_PRELOAD=/tmp/x.so\0"sv);
  EXPECT_EQ(ProcessVerdict::kLoaderOverride, EvaluateProcess(preload));
}

TEST(MagicanLinuxPeerRulesTest, PidFromFdinfoReadsOnlyALivePid) {
  EXPECT_EQ(PidFromFdinfo("pos:\t0\nflags:\t02000002\nmnt_id:\t15\n"
                          "ino:\t1057\nPid:\t4242\nNSpid:\t4242\n"),
            4242);
  EXPECT_EQ(PidFromFdinfo("Pid: 7"), 7);
  // Exited (-1), in an unseen pid namespace (0), absent or malformed.
  EXPECT_EQ(PidFromFdinfo("Pid:\t-1\n"), std::nullopt);
  EXPECT_EQ(PidFromFdinfo("Pid:\t0\n"), std::nullopt);
  EXPECT_EQ(PidFromFdinfo("pos:\t0\n"), std::nullopt);
  EXPECT_EQ(PidFromFdinfo(""), std::nullopt);
  EXPECT_EQ(PidFromFdinfo("Pid:\t\n"), std::nullopt);
  EXPECT_EQ(PidFromFdinfo("Pid:\t12x\n"), std::nullopt);
  EXPECT_EQ(PidFromFdinfo("Pid:\t99999999999\n"), std::nullopt);
  // Only a line that starts with the key.
  EXPECT_EQ(PidFromFdinfo("NSpid:\t5\n"), std::nullopt);
}

}  // namespace
}  // namespace magican::linux_peer
