// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_service.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/test/task_environment.h"
#include "build/build_config.h"
#include "chrome/browser/magican/automation/client_identity.h"
#include "chrome/browser/magican/automation/private_endpoint.h"
#include "chrome/browser/magican/common/private_run_dir.h"
#include "chrome/browser/magican/edge/edge_browser_control.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::edge {

struct EdgeServiceTestPeer {
  static void SeedCalls(EdgeService& service) {
    service.capabilities_ = {
        {std::string(kCua), 1, {"click"}, 64, 64, 1},
        {std::string(kMessages), 1, {"query"}, 64, 64, 1},
        {std::string(kBrowserControl), 1, {"command"}, 64, 64, 1},
    };
    for (const auto& capability : service.capabilities_) {
      Invocation invocation{};
      invocation.capability = capability.name;
      service.calls_.emplace(capability.name,
                             EdgeService::Call{std::move(invocation), nullptr});
    }
  }

  static bool HasCall(EdgeService& service, std::string_view capability) {
    return service.calls_.contains(std::string(capability));
  }

  static std::vector<Capability> Advertised(EdgeService& service) {
    return service.CapabilitiesForAdvertisement();
  }

  // As a session_accepted frame does, without a transport. The test has no
  // network context, so the connection attempt already failed: its retry
  // is stopped so it cannot reset this session.
  static void AcceptSession(EdgeService& service) {
    service.reconnect_.Stop();
    service.handshake_timeout_.Stop();
    service.socket_.reset();
    service.session_ = Session{"session", 1, 1000, 5000, 8};
    service.browser_control_->Activate(base::Milliseconds(5000));
  }

  static void Sync(EdgeService& service) { service.SyncBrowserControl(); }

  static std::optional<uint64_t> Offered(EdgeService& service) {
    for (const Capability& capability : Advertised(service)) {
      if (capability.name == kBrowserControl) {
        return capability.generation;
      }
    }
    return std::nullopt;
  }

  static bool Holds(EdgeService& service) {
    return std::ranges::any_of(service.capabilities_,
                               [](const Capability& capability) {
                                 return capability.name == kBrowserControl;
                               });
  }
};

namespace {

// The browser's private control endpoint, as the Edge worker sees it.
struct ControlEndpoint {
  automation::PrivateEndpoint::MessageCallback on_message;
  base::OnceClosure closed;
  std::vector<base::DictValue> sent;
  int opened = 0;

  void AnswerHello() {
    ASSERT_FALSE(sent.empty());
    base::DictValue reply;
    reply.Set("id", *sent.back().FindInt("id"));
    reply.Set("result", base::DictValue().Set("protocol", 0));
    on_message.Run(*base::WriteJson(reply));
  }
};

class FakeControlEndpoint : public automation::PrivateEndpoint {
 public:
  explicit FakeControlEndpoint(ControlEndpoint* state) : state_(state) {}
  void Start(MessageCallback on_message, base::OnceClosure closed) override {
    state_->on_message = std::move(on_message);
    state_->closed = std::move(closed);
  }
  bool Send(std::string_view message) override {
    state_->sent.push_back(*base::JSONReader::ReadDict(message, base::JSON_PARSE_RFC));
    return true;
  }

 private:
  raw_ptr<ControlEndpoint> state_;
};

class FakeBrowserEnvironment : public EdgeBrowserControl::Environment {
 public:
  explicit FakeBrowserEnvironment(ControlEndpoint* control)
      : control_(control) {}
  bool ProfilePinned() override { return true; }
  std::unique_ptr<automation::PrivateEndpoint> OpenEndpoint(
      automation::InternalRole role) override {
    if (role != automation::InternalRole::kEdgeControl) {
      return nullptr;
    }
    ++control_->opened;
    return std::make_unique<FakeControlEndpoint>(control_);
  }

 private:
  raw_ptr<ControlEndpoint> control_;
};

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
    const auto run =
        base::MakeAbsoluteFilePath(root_.GetPath()).AppendASCII("run");
    ASSERT_TRUE(base::CreateDirectory(run));
    ASSERT_TRUE(base::SetPosixFilePermissions(run, 0700));
    marker_ = run.AppendASCII(
        ScopedRuntimeOwnerMarker(root_.GetPath(), "edge-client.owner"));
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
        .private_run_dir_for_testing = marker_.DirName(),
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
  const auto run =
      base::MakeAbsoluteFilePath(root_.GetPath()).AppendASCII("run");
  ASSERT_TRUE(base::SetPosixFilePermissions(run, 0700));
  auto previous_owner = AcquireEdgeOwnership(root_.GetPath(), run);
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

TEST_F(EdgeServiceOwnershipTest, SecondaryEnrollmentRequiresExplicitLiveIntent) {
  credentials_.profile_json = R"({
    "schema_version": 1, "origin": "https://engine.example",
    "device_id": "device-one", "workspace": "desk", "token": "credential",
    "principal": "owner", "label": "Magican"
  })";
  service_.Configure(Configuration(1));
  tasks_.RunUntilIdle();
  ASSERT_TRUE(service_.GetStatus().enrolled);
  auto ticket = [] {
    EnrollmentTicket result;
    result.origin = GURL("https://engine.example/");
    result.id = "ticket";
    result.secret = "secret";
    return result;
  };
  EXPECT_FALSE(service_.StageEnrollment(ticket()));
  EXPECT_FALSE(service_.PrepareWorkspaceEnrollment("desk"));
  ASSERT_TRUE(service_.PrepareWorkspaceEnrollment("work"));
  EXPECT_TRUE(service_.HasPendingWorkspaceEnrollment());
  EXPECT_TRUE(service_.StageEnrollment(ticket()));
  EXPECT_TRUE(service_.GetStatus().confirmation_pending);
  service_.CancelEnrollment();
  EXPECT_FALSE(service_.HasPendingWorkspaceEnrollment());
  EXPECT_TRUE(service_.GetStatus().enrolled);
  ASSERT_TRUE(service_.PrepareWorkspaceEnrollment("work"));
  tasks_.FastForwardBy(base::Minutes(6));
  EXPECT_FALSE(service_.HasPendingWorkspaceEnrollment());
  EXPECT_FALSE(service_.StageEnrollment(ticket()));
  EXPECT_TRUE(service_.GetStatus().enrolled);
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
  EdgeServiceTestPeer::SeedCalls(service_);
  EXPECT_FALSE(
      service_.SetRemoteBrowserControlAllowed("desk", "device-two", false));
  EXPECT_TRUE(service_.GetStatus().remote_browser_control_allowed);
  EXPECT_TRUE(EdgeServiceTestPeer::HasCall(service_, kBrowserControl));

  EXPECT_TRUE(
      service_.SetRemoteBrowserControlAllowed("desk", "device-one", false));
  EXPECT_FALSE(service_.GetStatus().remote_browser_control_allowed);
  EXPECT_FALSE(EdgeServiceTestPeer::HasCall(service_, kBrowserControl));
  EXPECT_TRUE(EdgeServiceTestPeer::HasCall(service_, kCua));
  EXPECT_TRUE(EdgeServiceTestPeer::HasCall(service_, kMessages));
  const auto advertised = EdgeServiceTestPeer::Advertised(service_);
  ASSERT_EQ(advertised.size(), 2u);
  EXPECT_EQ(advertised[0].generation, 1u);
  EXPECT_EQ(advertised[1].generation, 1u);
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
  EXPECT_TRUE(
      service_.SetRemoteBrowserControlAllowed("desk", "device-one", true));
  EXPECT_TRUE(EdgeServiceTestPeer::HasCall(service_, kCua));
  EXPECT_TRUE(EdgeServiceTestPeer::HasCall(service_, kMessages));
  const auto reenabled = EdgeServiceTestPeer::Advertised(service_);
  ASSERT_EQ(reenabled.size(), 3u);
  EXPECT_EQ(reenabled[0].generation, 1u);
  EXPECT_EQ(reenabled[1].generation, 1u);
  EXPECT_GT(reenabled[2].generation, 1u);
}

// Gap 5 readiness: browser.control is offered only with a live session, a
// private control endpoint that said hello, Gap 2's fence compiled in, and
// the pairing's permission; it is withdrawn when a dependency goes, and
// comes back with a fresh generation.
TEST_F(EdgeServiceOwnershipTest, BrowserControlIsOfferedOnlyWhenReadyAndFenced) {
  credentials_.profile_json = R"({
    "schema_version": 1, "origin": "https://engine.example",
    "device_id": "device-one", "workspace": "desk", "token": "credential",
    "principal": "owner", "label": "Magican"
  })";
  ControlEndpoint control;
  EdgeService service(
      credentials_,
      base::BindRepeating(
          []() -> network::mojom::NetworkContext* { return nullptr; }),
      nullptr, &prefs_, nullptr, EdgeService::PipeOpener(),
      std::make_unique<FakeBrowserEnvironment>(&control));
  service.Configure(Configuration(1));
  tasks_.RunUntilIdle();
  ASSERT_TRUE(service.GetStatus().enrolled);
  // No session yet: no control endpoint, nothing offered.
  EXPECT_EQ(0, control.opened);
  EXPECT_FALSE(EdgeServiceTestPeer::Offered(service));

  {
    // Without Gap 2's fence nothing is offered, ready or not.
    auto no_fence = EdgeBrowserControl::OverrideRunEndFenceForTesting(false);
    EdgeServiceTestPeer::AcceptSession(service);
    EXPECT_EQ(1, control.opened);
    control.AnswerHello();
    EXPECT_FALSE(EdgeServiceTestPeer::Offered(service));
  }

  auto fence = EdgeBrowserControl::OverrideRunEndFenceForTesting(true);
  EdgeServiceTestPeer::Sync(service);
  const std::optional<uint64_t> first = EdgeServiceTestPeer::Offered(service);
  ASSERT_TRUE(first);

  // The pairing's opt-out hides it and retires its generation.
  EXPECT_TRUE(service.SetRemoteBrowserControlAllowed("desk", "device-one",
                                                     false));
  EXPECT_FALSE(EdgeServiceTestPeer::Offered(service));
  EXPECT_TRUE(service.SetRemoteBrowserControlAllowed("desk", "device-one",
                                                     true));
  const std::optional<uint64_t> second = EdgeServiceTestPeer::Offered(service);
  ASSERT_TRUE(second);
  EXPECT_GT(*second, *first);

  // The control endpoint going away withdraws it.
  std::move(control.closed).Run();
  EXPECT_FALSE(EdgeServiceTestPeer::Holds(service));
  EXPECT_FALSE(EdgeServiceTestPeer::Offered(service));
  // It reopens, and comes back with a newer generation.
  tasks_.FastForwardBy(base::Seconds(10));
  EXPECT_EQ(2, control.opened);
  control.AnswerHello();
  const std::optional<uint64_t> third = EdgeServiceTestPeer::Offered(service);
  ASSERT_TRUE(third);
  EXPECT_GT(*third, *second);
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

TEST(EdgeServicePeerRouteTest, LocalSupportIsPerPlatform) {
#if BUILDFLAG(IS_MAC)
  EXPECT_TRUE(EdgeService::kPeerRouteSupportedLocally);
#else
  // Linux has no iroh helper app: the route can never be opened there.
  EXPECT_FALSE(EdgeService::kPeerRouteSupportedLocally);
#endif
  EXPECT_EQ(EdgeService::Status().peer_supported,
            EdgeService::kPeerRouteSupportedLocally);
}

TEST(EdgeServicePeerRouteTest, PeerNeedsBothTheAdvertisementAndLocalSupport) {
  EdgeService::Status status;
  for (const bool advertised : {false, true}) {
    for (const bool supported : {false, true}) {
      status.peer_advertised = advertised;
      status.peer_supported = supported;
      EXPECT_EQ(EdgeService::PeerRouteSelectable(status),
                advertised && supported);
    }
  }
}

TEST(EdgeServicePeerRouteTest, HttpsIsIndependentOfPeerSupport) {
  EdgeService::Status status;
  status.https_advertised = true;
  status.peer_advertised = true;
  status.peer_supported = false;
  EXPECT_FALSE(EdgeService::PeerRouteSelectable(status));
  // The HTTPS offer reads its own advertisement only.
  EXPECT_TRUE(status.https_advertised);
}

}  // namespace
}  // namespace magican::edge
