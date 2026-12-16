// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_pipe.h"

#include <optional>
#include <string>
#include <vector>

#include "base/base_paths.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/path_service.h"
#include "chrome/browser/magican/edge/edge_enrollment.h"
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

// A relay-hosted engine (C1 hosted relay, F1). Its origin is its label host
// and its reach names our relay and no LAN route.
constexpr char kHostedOrigin[] = "https://uvgmhdcagkovedbf.a.test/";
constexpr char kHostedRelay[] = "https://relay.a.test./";
constexpr char kHostedBearer[] = "fixture-hosted-token";
constexpr char kLocalKey[] =
    "did:key:z6MkjchhfUsD6mV8XFpK8BAgrS5Pn1GHM8iQc6QMdLLDjSuS";

// chrome/test/data/magican/edge/hosted_relay_engine.json: the engine's
// enrollment exchange and devices/me replies.
std::optional<base::DictValue> ReadHostedFixture() {
  base::FilePath path;
  std::string json;
  if (!base::PathService::Get(base::DIR_SRC_TEST_DATA_ROOT, &path) ||
      !base::ReadFileToString(path.AppendASCII("chrome")
                                  .AppendASCII("test")
                                  .AppendASCII("data")
                                  .AppendASCII("magican")
                                  .AppendASCII("edge")
                                  .AppendASCII("hosted_relay_engine.json"),
                              &json)) {
    return std::nullopt;
  }
  return base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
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

TEST(EdgePipeTest, ScopedSelectionCannotMoveToAnotherOwnerOrPrincipal) {
  const GURL origin("https://engine.example/");
  const EdgePairingKey pairing{origin, "workspace", "device", "test-bearer"};
  const base::FilePath owner(FILE_PATH_LITERAL("/profiles/Default"));
  const base::FilePath other(FILE_PATH_LITERAL("/profiles/Profile 1"));
  auto record = SealEdgePipeTargetForOwner(FixtureTarget(), pairing, "ada", owner);
  ASSERT_TRUE(record);
  EXPECT_EQ(OpenEdgePipeTargetForOwner(*record, pairing, "ada", owner), FixtureTarget());
  EXPECT_FALSE(OpenEdgePipeTargetForOwner(*record, pairing, "ada", other));
  EXPECT_FALSE(OpenEdgePipeTargetForOwner(*record, pairing, "other", owner));
  auto changed_workspace = record->Clone();
  changed_workspace.Set("workspace", "other");
  EXPECT_FALSE(OpenEdgePipeTargetForOwner(changed_workspace, pairing, "ada", owner));
  record->Set("owner", other.AsUTF8Unsafe());
  EXPECT_FALSE(OpenEdgePipeTargetForOwner(*record, pairing, "ada", other));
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

TEST(EdgePipeTest, HostedRelayEngineExchangeCarriesAnEmptyGateway) {
  const auto fixture = ReadHostedFixture();
  ASSERT_TRUE(fixture);
  const auto* exchange = fixture->FindDict("enrollment_exchange");
  ASSERT_TRUE(exchange);
  const auto* device = exchange->FindString("device_id");
  ASSERT_TRUE(device);
  const auto response = base::WriteJson(*exchange);
  ASSERT_TRUE(response);

  auto ticket = ParseEnrollmentLink(
      GURL("magican://connect?base=https%3A%2F%2Fuvgmhdcagkovedbf.a.test"
           "&kind=desktop&id=hosted-ticket&secret=hosted-secret"));
  ASSERT_TRUE(ticket);
  EXPECT_EQ(GURL(kHostedOrigin), ticket->origin);

  const auto profile =
      DecodeEnrolledProfile(ticket->origin, *device, *response);
  ASSERT_TRUE(profile);
  const auto fields =
      base::JSONReader::ReadDict(*profile, base::JSON_PARSE_RFC);
  ASSERT_TRUE(fields);
  const auto* origin = fields->FindString("origin");
  ASSERT_TRUE(origin);
  EXPECT_EQ("https://uvgmhdcagkovedbf.a.test", *origin);
  EXPECT_FALSE(fields->contains("cloudflare_access"));
  // An authoritative empty header set: no Access pair and no secret.
  const auto* gateway = fields->FindDict("outer_gateway_headers");
  ASSERT_TRUE(gateway);
  const auto* headers = gateway->FindList("headers");
  ASSERT_TRUE(headers);
  EXPECT_TRUE(headers->empty());
  // The gateway object is bound to the label origin.
  EXPECT_FALSE(
      DecodeEnrolledProfile(GURL("https://relay.a.test/"), *device, *response));
}

TEST(EdgePipeTest, HostedRelayReachHasNoLanAndPinsOnlyTheRelay) {
  const auto fixture = ReadHostedFixture();
  ASSERT_TRUE(fixture);
  const auto* devices_me = fixture->FindDict("devices_me");
  ASSERT_TRUE(devices_me);
  const auto* device = devices_me->FindString("device_id");
  const auto* server_id = devices_me->FindStringByDottedPath("reach.server_id");
  const auto* node = devices_me->FindStringByDottedPath("reach.peer.node_id");
  ASSERT_TRUE(device && server_id && node);
  const auto reply = base::WriteJson(*devices_me);
  ASSERT_TRUE(reply);
  const GURL origin(kHostedOrigin);
  const EdgePairingKey pairing{origin, "default", *device, kHostedBearer};

  auto routes = ParseEdgeRouteAdvertisement(*reply, pairing, {}, {});
  ASSERT_TRUE(routes);
  EXPECT_EQ(*server_id, routes->server_id);
  EXPECT_FALSE(routes->lan);
  EXPECT_TRUE(routes->https);
  EXPECT_TRUE(routes->peer);

  // What peer-to-peer setup pins once the helper has returned this
  // browser's key (OnIrohDiscovery).
  const auto target = ParseEdgePairedReach(*reply, kLocalKey, pairing);
  ASSERT_TRUE(target);
  EXPECT_EQ(*server_id, target->server_id);
  EXPECT_EQ(*node, target->peer_node_id);
  EXPECT_EQ(kLocalKey, target->paired_local_key);
  EXPECT_TRUE(target->direct.empty());
  EXPECT_EQ(std::vector<std::string>{kHostedRelay}, target->relays);

  auto sealed = SealEdgePipeTarget(*target, pairing);
  ASSERT_TRUE(sealed);
  EXPECT_EQ(OpenEdgePipeTarget(*sealed, pairing), target);
  auto refresh = ParsePinnedEdgeReach(*reply, *target, pairing);
  ASSERT_TRUE(refresh.has_value());
  EXPECT_EQ(*target, *refresh);

  // Another label is another server, even under the same zone and relay.
  const GURL other("https://xkqwmbjrtdpzlnfa.a.test/");
  EXPECT_FALSE(ParseEdgePairedReach(
      *reply, kLocalKey, {other, "default", *device, kHostedBearer}));
}

}  // namespace
}  // namespace magican::edge
