// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/iroh/paired_pipe_target.h"

#include <string>
#include <utility>
#include <vector>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::iroh {
namespace {

constexpr char kServerId[] = "9dcfb085-8b21-4257-8d9a-e1e2378e74c9";
constexpr char kServerKey[] =
    "did:key:z6MktwupdmLXVVqTzCw4i46r4uGyosGXRnR3XjN4Zq7oMMsw";
constexpr char kLocalKey[] =
    "did:key:z6MkjchhfUsD6mV8XFpK8BAgrS5Pn1GHM8iQc6QMdLLDjSuS";

base::DictValue Reach() {
  base::DictValue peer;
  peer.Set("node_id", kServerKey);
  peer.Set("direct_addrs", base::ListValue()
                               .Append("192.168.1.23:49321")
                               .Append("[2001:db8::1]:443")
                               .Append("name.example:3000")
                               .Append("0.0.0.0:3000"));
  peer.Set("relay_urls", base::ListValue()
                             .Append("https://relay.example/")
                             .Append("https://user:password@relay.example/")
                             .Append("http://relay.example/"));
  return base::DictValue()
      .Set("version", 1)
      .Set("server_id", kServerId)
      .Set("peer_status", "available")
      .Set("peer", std::move(peer));
}

TEST(PairedPipeTargetTest, UsesOnlyUsableHintsForPinnedPeer) {
  auto target =
      TargetForPairedReach(Reach(), {kServerId, kServerKey, kLocalKey});
  ASSERT_TRUE(target.has_value());
  EXPECT_EQ(kServerId, target->server_id);
  EXPECT_EQ(kServerKey, target->peer_node_id);
  EXPECT_EQ(kLocalKey, target->paired_local_key);
  EXPECT_EQ(
      (std::vector<std::string>{"192.168.1.23:49321", "[2001:db8::1]:443"}),
      target->direct);
  EXPECT_EQ((std::vector<std::string>{"https://relay.example/"}),
            target->relays);
}

TEST(PairedPipeTargetTest, RefusesChangedPinAndPausedPeer) {
  const PipePairingPin pairing{kServerId, kServerKey, kLocalKey};
  auto reach = Reach();
  auto changed_server = TargetForPairedReach(
      reach, {"27990bd3-2e70-41b4-8caf-c67d4a2b42cc", kServerKey, kLocalKey});
  ASSERT_FALSE(changed_server.has_value());
  EXPECT_EQ(PipeReachError::kPairingMismatch, changed_server.error());

  auto changed_peer =
      TargetForPairedReach(reach, {kServerId, kLocalKey, kLocalKey});
  ASSERT_FALSE(changed_peer.has_value());
  EXPECT_EQ(PipeReachError::kPairingMismatch, changed_peer.error());

  reach.Set("peer_status", "paused");
  reach.Remove("peer");
  auto paused = TargetForPairedReach(reach, pairing);
  ASSERT_FALSE(paused.has_value());
  EXPECT_EQ(PipeReachError::kUnavailable, paused.error());
}

// A relay-hosted engine advertises no LAN origin and may have no usable
// direct address. Its relay is the root-anchored name of our relay host.
TEST(PairedPipeTargetTest, RelayOnlyReachKeepsTheHostedRelay) {
  const PipePairingPin pairing{kServerId, kServerKey, kLocalKey};
  auto reach = Reach();
  reach.Set("lan_origin", base::Value());
  reach.Set("public_origin", "https://uvgmhdcagkovedbf.a.test");
  base::DictValue* peer = reach.FindDict("peer");
  ASSERT_TRUE(peer);
  peer->Set("direct_addrs", base::ListValue());
  peer->Set("relay_urls", base::ListValue().Append("https://relay.a.test./"));
  auto target = TargetForPairedReach(reach, pairing);
  ASSERT_TRUE(target.has_value());
  EXPECT_TRUE(target->direct.empty());
  EXPECT_EQ((std::vector<std::string>{"https://relay.a.test./"}),
            target->relays);

  // With no direct address, an unusable relay leaves no route at all.
  peer = reach.FindDict("peer");
  ASSERT_TRUE(peer);
  peer->Set("relay_urls", base::ListValue().Append("http://relay.a.test./"));
  auto unusable = TargetForPairedReach(reach, pairing);
  ASSERT_FALSE(unusable.has_value());
  EXPECT_EQ(PipeReachError::kUnavailable, unusable.error());
}

}  // namespace
}  // namespace magican::iroh
