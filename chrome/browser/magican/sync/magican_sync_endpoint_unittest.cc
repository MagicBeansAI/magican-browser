// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_endpoint.h"

#include <string>

#include "base/test/bind.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::sync {
namespace {

constexpr char kToken[] =
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";

TEST(MagicanSyncEndpointTest, AcceptsLoopbackOriginsAndAToken) {
  std::optional<LocalSyncEndpoint> endpoint;
  ASSERT_TRUE(
      ParseLocalSyncEndpoint("http://127.0.0.1:3002", kToken, &endpoint));
  ASSERT_TRUE(endpoint);
  EXPECT_EQ(endpoint->origin, GURL("http://127.0.0.1:3002/"));
  EXPECT_EQ(endpoint->token, kToken);
  ASSERT_TRUE(ParseLocalSyncEndpoint("http://[::1]:3002/", kToken, &endpoint));
  EXPECT_EQ(endpoint->origin.host(), "[::1]");
}

TEST(MagicanSyncEndpointTest, NullsTurnLocalSyncOff) {
  std::optional<LocalSyncEndpoint> endpoint =
      LocalSyncEndpoint{GURL("http://127.0.0.1:1/"), kToken};
  ASSERT_TRUE(ParseLocalSyncEndpoint("", "", &endpoint));
  EXPECT_FALSE(endpoint);
}

TEST(MagicanSyncEndpointTest, RefusesAnythingElse) {
  std::optional<LocalSyncEndpoint> endpoint;
  for (const char* origin :
       {"https://127.0.0.1:3002", "http://localhost:3002",
        "http://192.168.1.20:3002", "http://127.0.0.1", "http://127.0.0.1:3002/x",
        "http://127.0.0.1:3002/?q", "http://user@127.0.0.1:3002",
        "http://example.test:3002", "not a url"}) {
    EXPECT_FALSE(ParseLocalSyncEndpoint(origin, kToken, &endpoint)) << origin;
  }
  EXPECT_FALSE(ParseLocalSyncEndpoint("http://127.0.0.1:3002",
                                      std::string(63, 'a'), &endpoint));
  EXPECT_FALSE(ParseLocalSyncEndpoint("http://127.0.0.1:3002",
                                      std::string(64, 'A'), &endpoint));
  EXPECT_FALSE(ParseLocalSyncEndpoint("http://127.0.0.1:3002", "", &endpoint));
  EXPECT_FALSE(ParseLocalSyncEndpoint("", kToken, &endpoint));
}

TEST(MagicanSyncEndpointTest, ObserversSeeEveryChange) {
  int changes = 0;
  base::CallbackListSubscription subscription = AddLocalSyncEndpointObserver(
      base::BindLambdaForTesting([&] { ++changes; }));
  SetLocalSyncEndpoint(LocalSyncEndpoint{GURL("http://127.0.0.1:3002/"), kToken});
  ASSERT_TRUE(GetLocalSyncEndpoint());
  EXPECT_EQ(GetLocalSyncEndpoint()->token, kToken);
  SetLocalSyncEndpoint(std::nullopt);
  EXPECT_FALSE(GetLocalSyncEndpoint());
  EXPECT_EQ(changes, 2);
}

TEST(MagicanSyncEndpointTest, GenerationFencesTokenRotationOnTheSameOrigin) {
  const GURL origin("http://127.0.0.1:3002/");
  SetLocalSyncEndpoint(LocalSyncEndpoint{origin, kToken});
  const auto generation = GetLocalSyncEndpointGeneration();
  SetLocalSyncEndpoint(LocalSyncEndpoint{origin, kToken});
  EXPECT_EQ(GetLocalSyncEndpointGeneration(), generation);
  SetLocalSyncEndpoint(LocalSyncEndpoint{origin, std::string(64, 'b')});
  EXPECT_EQ(GetLocalSyncEndpointGeneration(), generation + 1);
  SetLocalSyncEndpoint(std::nullopt);
  EXPECT_EQ(GetLocalSyncEndpointGeneration(), generation + 2);
}

}  // namespace
}  // namespace magican::sync
