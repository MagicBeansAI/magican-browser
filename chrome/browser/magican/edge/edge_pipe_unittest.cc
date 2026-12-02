// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_pipe.h"

#include <string>

#include "base/json/json_writer.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::edge {
namespace {

iroh::PipeTarget FixtureTarget() {
  return {
      .server_id = "2ce1f743-873c-4c2b-81b6-e3bac0e266d5",
      .peer_node_id = "did:key:z" + std::string(47, 'A'),
      .paired_local_key = "did:key:z" + std::string(47, 'B'),
      .direct = {"192.168.1.9:49152"},
      .relays = {"https://relay.example/"},
  };
}

TEST(EdgePipeTest, RestoresOnlyTheSameAuthenticatedPairing) {
  const GURL origin("https://engine.example/");
  const EdgePairingKey pairing{origin, "workspace", "device", "test-bearer"};
  const auto target = FixtureTarget();
  auto sealed = SealEdgePipeTarget(target, pairing);
  ASSERT_TRUE(sealed);
  EXPECT_EQ(OpenEdgePipeTarget(*sealed, pairing), target);
  EXPECT_EQ(sealed->FindString("selection")->find("test-bearer"),
            std::string::npos);
  EXPECT_FALSE(OpenEdgePipeTarget(
      *sealed, {origin, "workspace", "device", "rotated-bearer"}));
  EXPECT_FALSE(OpenEdgePipeTarget(
      *sealed, {origin, "different-workspace", "device", "test-bearer"}));
  sealed->Set("selection", "{}");
  EXPECT_FALSE(OpenEdgePipeTarget(*sealed, pairing));
}

TEST(EdgePipeTest, DiscoverRequiresTheExactPublicOriginAndDevice) {
  const GURL origin("https://engine.example/");
  const EdgePairingKey pairing{origin, "workspace", "device", "test-bearer"};
  const auto target = FixtureTarget();
  auto reach = EdgeReachForTarget(target);
  reach.Set("public_origin", "https://engine.example");
  auto reply = base::DictValue()
                   .Set("device_id", "device")
                   .Set("workspace", "workspace")
                   .Set("reach", std::move(reach));
  auto encoded = base::WriteJson(reply);
  ASSERT_TRUE(encoded);
  EXPECT_EQ(ParseEdgePairedReach(*encoded, target.paired_local_key, pairing),
            target);
  reply.Set("device_id", "another-device");
  encoded = base::WriteJson(reply);
  ASSERT_TRUE(encoded);
  EXPECT_FALSE(
      ParseEdgePairedReach(*encoded, target.paired_local_key, pairing));
}

TEST(EdgePipeTest, AdvertisementUsesPinnedReachAndAllowsUnavailableRoutes) {
  const GURL origin("https://engine.example/");
  const EdgePairingKey pairing{origin, "workspace", "device", "test-bearer"};
  const auto target = FixtureTarget();
  auto reach = EdgeReachForTarget(target);
  reach.Set("public_origin", "https://engine.example");
  reach.Set("lan_origin", "http://192.168.1.9:3002");
  auto encode = [&] {
    return base::WriteJson(base::DictValue()
                               .Set("device_id", "device")
                               .Set("workspace", "workspace")
                               .Set("reach", reach.Clone()));
  };
  auto reply = encode();
  ASSERT_TRUE(reply);
  auto routes = ParseEdgeRouteAdvertisement(*reply, pairing, target.server_id,
                                            target.peer_node_id);
  ASSERT_TRUE(routes);
  EXPECT_TRUE(routes->lan);
  EXPECT_TRUE(routes->https);
  EXPECT_TRUE(routes->peer);

  const auto other_node = "did:key:z" + std::string(47, 'C');
  routes = ParseEdgeRouteAdvertisement(*reply, pairing, target.server_id,
                                       other_node);
  ASSERT_TRUE(routes);
  EXPECT_FALSE(routes->peer);
  EXPECT_TRUE(routes->https);

  reach.Remove("public_origin");
  reach.Set("lan_origin", "http://127.0.0.1:3002");
  reach.Set("peer_status", "disabled");
  reach.Remove("peer");
  reply = encode();
  ASSERT_TRUE(reply);
  routes = ParseEdgeRouteAdvertisement(*reply, pairing, target.server_id, {});
  ASSERT_TRUE(routes);
  EXPECT_FALSE(routes->lan);
  EXPECT_FALSE(routes->https);
  EXPECT_FALSE(routes->peer);

  reach.Set("server_id", "18e56500-848a-4fb8-b9f0-a3f2b180cf61");
  reply = encode();
  ASSERT_TRUE(reply);
  EXPECT_FALSE(
      ParseEdgeRouteAdvertisement(*reply, pairing, target.server_id, {}));
}

TEST(EdgePipeTest, PrivateOriginIsExactNumericIpv4LoopbackWithAPort) {
  EXPECT_TRUE(IsPrivatePipeOrigin(GURL("http://127.0.0.1:46127/")));
  for (const auto* spec : {"http://127.0.0.1/", "http://127.0.0.2:46127/",
                           "http://localhost:46127/", "http://[::1]:46127/",
                           "http://127.0.0.1:46127/settings",
                           "http://127.0.0.1:46127/?redirect=1"}) {
    EXPECT_FALSE(IsPrivatePipeOrigin(GURL(spec))) << spec;
  }
}

TEST(EdgePipeTest, RefreshUpdatesHintsWithinThePinnedPeer) {
  const GURL origin("https://engine.example/");
  const EdgePairingKey pairing{origin, "workspace", "device", "test-bearer"};
  const auto pinned = FixtureTarget();
  auto changed = pinned;
  changed.direct = {"192.168.1.19:49152"};
  changed.relays = {"https://new-relay.example/"};
  auto reply_for = [](const iroh::PipeTarget& target) {
    return base::WriteJson(
        base::DictValue()
            .Set("device_id", "device")
            .Set("workspace", "workspace")
            .Set("reach", EdgeReachForTarget(target).Set(
                              "public_origin", "https://engine.example")));
  };
  auto reply = reply_for(changed);
  ASSERT_TRUE(reply);
  auto refresh = ParsePinnedEdgeReach(*reply, pinned, pairing);
  ASSERT_TRUE(refresh.has_value());
  EXPECT_EQ(*refresh, changed);

  changed.server_id = "18e56500-848a-4fb8-b9f0-a3f2b180cf61";
  reply = reply_for(changed);
  ASSERT_TRUE(reply);
  refresh = ParsePinnedEdgeReach(*reply, pinned, pairing);
  ASSERT_FALSE(refresh.has_value());
  EXPECT_EQ(refresh.error(), iroh::PipeReachError::kPairingMismatch);

  changed.server_id = pinned.server_id;
  changed.peer_node_id = "did:key:z" + std::string(47, 'C');
  reply = reply_for(changed);
  ASSERT_TRUE(reply);
  refresh = ParsePinnedEdgeReach(*reply, pinned, pairing);
  ASSERT_FALSE(refresh.has_value());
  EXPECT_EQ(refresh.error(), iroh::PipeReachError::kPairingMismatch);
}

}  // namespace
}  // namespace magican::edge
