// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/client_identity.h"

#include "testing/gmock/include/gmock/gmock.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::automation {
namespace {

TEST(MagicanClientIdentityTest, UnverifiedPeerMayClaimAnything) {
  EXPECT_TRUE(MayClaimClient(PeerIdentity::Unverified(), "magician"));
  EXPECT_TRUE(MayClaimClient(PeerIdentity::Unverified(), "agent-browser"));
}

TEST(MagicanClientIdentityTest, VerifiedPeerMayClaimOnlyItsClients) {
  const PeerIdentity daemon = PeerIdentity::Verified("com.magicbeans.magician");
  EXPECT_TRUE(MayClaimClient(daemon, "magician"));
  EXPECT_TRUE(MayClaimClient(daemon, "magicvault"));
  EXPECT_FALSE(MayClaimClient(daemon, "agent-browser"));

  const PeerIdentity agent =
      PeerIdentity::Verified("ai.magicbeans.magican.agent-browser");
  EXPECT_TRUE(MayClaimClient(agent, "agent-browser"));
  EXPECT_FALSE(MayClaimClient(agent, "magician"));
  EXPECT_FALSE(MayClaimClient(agent, "magicvault"));
  // The old guess (a bare executable's default identifier) is no longer
  // admitted (P1 exit G3).
  EXPECT_FALSE(
      MayClaimClient(PeerIdentity::Verified("agent-browser"), "agent-browser"));

  EXPECT_FALSE(
      MayClaimClient(PeerIdentity::Verified("com.example.other"), "magician"));
}

// Gap 5: an internal role claims only its own client, and is not verified,
// so it confers no observe authority.
TEST(MagicanClientIdentityTest, InternalRoleClaimsOnlyItsClient) {
  const PeerIdentity control = PeerIdentity::Internal(InternalRole::kEdgeControl);
  EXPECT_FALSE(control.verified);
  EXPECT_TRUE(MayClaimClient(control, "magician"));
  EXPECT_FALSE(MayClaimClient(control, "agent-browser"));
  EXPECT_FALSE(MayClaimClient(control, "magicvault"));

  const PeerIdentity worker = PeerIdentity::Internal(InternalRole::kEdgeWorker);
  EXPECT_TRUE(MayClaimClient(worker, "agent-browser"));
  EXPECT_FALSE(MayClaimClient(worker, "magician"));
  EXPECT_FALSE(MayClaimClient(worker, "magicvault"));

  EXPECT_EQ(InternalRole::kNone, PeerIdentity::Unverified().internal_role);
  EXPECT_EQ(InternalRole::kNone,
            PeerIdentity::Verified("com.magicbeans.magician").internal_role);
}

TEST(MagicanClientIdentityTest, EdgeLanesCarryThePrefix) {
  EXPECT_TRUE(IsEdgeLane("magican-edge:0f3a"));
  EXPECT_FALSE(IsEdgeLane("magican-edge:"));
  EXPECT_FALSE(IsEdgeLane("thread-1"));
  EXPECT_FALSE(IsEdgeLane("x-magican-edge:1"));
}

TEST(MagicanClientIdentityTest, AdmittedIdentifiersAreDistinct) {
  EXPECT_THAT(
      AdmittedSigningIdentifiers(),
      testing::UnorderedElementsAre("com.magicbeans.magician",
                                    "ai.magicbeans.magican.agent-browser"));
}

}  // namespace
}  // namespace magican::automation
