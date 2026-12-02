// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_service.h"

#include <utility>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/test/task_environment.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::edge {
namespace {

class TestCredentials : public EdgeCredentialReader {
 public:
  void ReadAuthorizedEdgeProfile(GURL, Callback reply) override {
    ++background_reads;
    std::move(reply).Run(std::nullopt);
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
  EdgeService service_{credentials_, {}, nullptr};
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

}  // namespace
}  // namespace magican::edge
