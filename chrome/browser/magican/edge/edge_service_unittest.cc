// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_service.h"

#include <utility>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/test/task_environment.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::edge {
namespace {

class TestCredentials : public EdgeCredentialReader {
 public:
  void ReadAuthorizedEdgeProfile(GURL, Callback reply) override {
    ++background_reads;
    std::move(reply).Run(profile_json);
  }
  void RetryEdgeProfileAuthorization(GURL, Callback reply) override {
    authorization = std::move(reply);
  }
  void StoreEdgeProfile(GURL, std::string, MutationCallback reply) override {
    std::move(reply).Run(false);
  }
  void ReadAuthorizedEngineBearer(GURL, Callback reply) override {
    std::move(reply).Run(std::nullopt);
  }
  void DeleteEdgeProfile(GURL, std::string, MutationCallback reply) override {
    std::move(reply).Run(false);
  }

  std::optional<std::string> profile_json;
  int background_reads = 0;
  Callback authorization;
};

class EdgeServiceOwnershipTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(root_.CreateUniqueTempDir());
    const auto run = root_.GetPath().AppendASCII("run");
    ASSERT_TRUE(base::CreateDirectory(run));
    marker_ = run.AppendASCII("edge-client.owner");
    ASSERT_TRUE(base::WriteFile(marker_, "browser\n"));
    ASSERT_TRUE(base::SetPosixFilePermissions(marker_, 0600));
    prefs_.registry()->RegisterDictionaryPref(
        prefs::kMagicanEdgeBrowserControl);
    prefs_.registry()->RegisterDictionaryPref(prefs::kMagicanEdgeIrohSelection);
  }

  EdgeConfiguration Configuration(uint64_t revision) const {
    return {
        .runtime_root = root_.GetPath(),
        .origin = GURL("https://engine.example/"),
        .credential_revision = revision,
        .engine_session_active = true,
        .cua_operations = {},
        .messages_available = false,
    };
  }

  base::test::TaskEnvironment tasks_{
      base::test::TaskEnvironment::TimeSource::MOCK_TIME};
  base::ScopedTempDir root_;
  base::FilePath marker_;
  TestCredentials credentials_;
  TestingPrefServiceSimple prefs_;
  EdgeService service_{
      credentials_,
      base::BindRepeating(
          []() -> network::mojom::NetworkContext* { return nullptr; }),
      nullptr, &prefs_};
};

TEST_F(EdgeServiceOwnershipTest,
       RetriesWhileTheOldCredentialCallbackOwnsLease) {
  service_.Configure(Configuration(1));
  tasks_.RunUntilIdle();
  ASSERT_TRUE(service_.GetStatus().owner);
  EXPECT_EQ(1, credentials_.background_reads);

  service_.RetryCredentials();
  ASSERT_TRUE(credentials_.authorization);
  service_.Configure(Configuration(2));
  tasks_.RunUntilIdle();
  EXPECT_FALSE(service_.GetStatus().owner);
  EXPECT_TRUE(service_.GetStatus().working);

  tasks_.FastForwardBy(base::Seconds(10));
  EXPECT_FALSE(service_.GetStatus().owner);
  EXPECT_EQ(1, credentials_.background_reads);

  std::move(credentials_.authorization).Run(std::nullopt);
  tasks_.FastForwardBy(base::Seconds(10));
  EXPECT_TRUE(service_.GetStatus().owner);
  EXPECT_FALSE(service_.GetStatus().working);
  EXPECT_EQ(2, credentials_.background_reads);
}

TEST_F(EdgeServiceOwnershipTest, StopsRetryingWhenMarkerSelectsDesktop) {
  auto previous_owner = AcquireEdgeOwnership(root_.GetPath());
  ASSERT_TRUE(previous_owner.lease.is_valid());
  service_.Configure(Configuration(1));
  tasks_.RunUntilIdle();
  EXPECT_FALSE(service_.GetStatus().owner);
  EXPECT_TRUE(service_.GetStatus().working);

  ASSERT_TRUE(base::DeleteFile(marker_));
  previous_owner.lease.reset();
  tasks_.FastForwardBy(base::Seconds(10));
  EXPECT_FALSE(service_.GetStatus().owner);
  EXPECT_FALSE(service_.GetStatus().working);
  EXPECT_EQ(0, credentials_.background_reads);
}

TEST_F(EdgeServiceOwnershipTest, BrowserControlPreferencePinsThePairing) {
  credentials_.profile_json = R"({
    "schema_version": 1, "origin": "https://engine.example",
    "device_id": "device-one", "workspace": "desk", "token": "credential",
    "principal": "owner", "label": "Magican"
  })";
  service_.Configure(Configuration(1));
  tasks_.RunUntilIdle();
  ASSERT_TRUE(service_.GetStatus().enrolled);
  EXPECT_TRUE(service_.GetStatus().remote_browser_control_allowed);
  EXPECT_FALSE(
      service_.SetRemoteBrowserControlAllowed("desk", "device-two", false));
  EXPECT_TRUE(service_.GetStatus().remote_browser_control_allowed);
  EXPECT_TRUE(
      service_.SetRemoteBrowserControlAllowed("desk", "device-one", false));
  EXPECT_FALSE(service_.GetStatus().remote_browser_control_allowed);
  const auto* server = prefs_.GetDict(prefs::kMagicanEdgeBrowserControl)
                           .FindDict("https://engine.example/");
  ASSERT_TRUE(server);
  const auto* workspace = server->FindDict("desk");
  ASSERT_TRUE(workspace);
  EXPECT_EQ(workspace->FindBool("device-one"), std::optional(false));
  EXPECT_FALSE(workspace->FindBool("device-two"));
  EXPECT_FALSE(
      service_.SetRemoteBrowserControlAllowed("other", "device-one", true));
  EXPECT_FALSE(service_.GetStatus().remote_browser_control_allowed);
}

TEST_F(EdgeServiceOwnershipTest, PairedIrohSelectionWaitsForLiveLease) {
  credentials_.profile_json = R"({
    "schema_version": 1, "origin": "https://engine.example",
    "device_id": "device-one", "workspace": "desk", "token": "credential",
    "principal": "owner", "label": "Magican"
  })";
  const GURL origin("https://engine.example/");
  // A stale selection for the correct profile must not fall back to HTTPS.
  prefs_.SetDict(prefs::kMagicanEdgeIrohSelection,
                 base::DictValue().Set(origin.spec(), base::DictValue()));
  service_.Configure(Configuration(1));
  tasks_.RunUntilIdle();
  EXPECT_TRUE(service_.GetStatus().enrolled);
  EXPECT_TRUE(service_.GetStatus().iroh_selected);
  EXPECT_FALSE(service_.EffectiveEngineBaseUrl());
  EXPECT_EQ(service_.GetStatus().origin, origin);
  EXPECT_EQ(1, credentials_.background_reads);

  service_.SelectHttpsTransport();
  EXPECT_FALSE(service_.GetStatus().iroh_selected);
  EXPECT_EQ(service_.EffectiveEngineBaseUrl(), origin);
  EXPECT_EQ(1, credentials_.background_reads);
}

}  // namespace
}  // namespace magican::edge
