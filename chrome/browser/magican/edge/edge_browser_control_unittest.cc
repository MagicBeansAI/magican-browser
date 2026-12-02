// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_browser_control.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/automation/client_identity.h"
#include "chrome/browser/magican/automation/private_endpoint.h"
#include "chrome/browser/magican/edge/edge_protocol.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::edge {
namespace {

using automation::InternalRole;

// What one fake private endpoint saw, kept after the endpoint is gone.
struct EndpointRecord {
  InternalRole role = InternalRole::kNone;
  std::vector<base::DictValue> sent;
  automation::PrivateEndpoint::MessageCallback on_message;
  base::OnceClosure closed;
  bool destroyed = false;

  // The commands sent with `method`.
  std::vector<const base::DictValue*> Sent(std::string_view method) const {
    std::vector<const base::DictValue*> matching;
    for (const base::DictValue& message : sent) {
      const std::string* name = message.FindString("method");
      if (name && *name == method) {
        matching.push_back(&message);
      }
    }
    return matching;
  }

  // Answers the last command sent with `method`.
  void Reply(std::string_view method, base::DictValue result) {
    std::vector<const base::DictValue*> matching = Sent(method);
    ASSERT_FALSE(matching.empty()) << method;
    base::DictValue reply;
    reply.Set("id", *matching.back()->FindInt("id"));
    reply.Set("result", std::move(result));
    Deliver(reply);
  }

  void Deliver(const base::DictValue& message) {
    ASSERT_TRUE(on_message);
    on_message.Run(*base::WriteJson(message));
  }
};

class FakeEndpoint : public automation::PrivateEndpoint {
 public:
  explicit FakeEndpoint(EndpointRecord* record) : record_(record) {}
  ~FakeEndpoint() override { record_->destroyed = true; }

  void Start(MessageCallback on_message, base::OnceClosure closed) override {
    record_->on_message = std::move(on_message);
    record_->closed = std::move(closed);
  }
  bool Send(std::string_view message) override {
    std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(message);
    EXPECT_TRUE(parsed) << message;
    if (parsed) {
      record_->sent.push_back(std::move(*parsed));
    }
    return true;
  }

 private:
  raw_ptr<EndpointRecord> record_;
};

struct EnvironmentState {
  bool pinned = true;
  bool automation_serving = true;
  std::vector<std::unique_ptr<EndpointRecord>> endpoints;

  EndpointRecord* Last(InternalRole role) {
    for (auto it = endpoints.rbegin(); it != endpoints.rend(); ++it) {
      if ((*it)->role == role) {
        return it->get();
      }
    }
    return nullptr;
  }
  size_t Count(InternalRole role) const {
    size_t count = 0;
    for (const auto& endpoint : endpoints) {
      count += endpoint->role == role;
    }
    return count;
  }
};

class FakeEnvironment : public EdgeBrowserControl::Environment {
 public:
  explicit FakeEnvironment(EnvironmentState* state) : state_(state) {}

  bool ProfilePinned() override { return state_->pinned; }
  std::unique_ptr<automation::PrivateEndpoint> OpenEndpoint(
      InternalRole role) override {
    if (!state_->automation_serving) {
      return nullptr;
    }
    auto record = std::make_unique<EndpointRecord>();
    record->role = role;
    state_->endpoints.push_back(std::move(record));
    return std::make_unique<FakeEndpoint>(state_->endpoints.back().get());
  }

 private:
  raw_ptr<EnvironmentState> state_;
};

struct CallResult {
  bool done = false;
  std::optional<base::Value> payload;
  std::string error;
};

class MagicanEdgeBrowserControlTest : public testing::Test {
 protected:
  void SetUp() override {
    control_ = std::make_unique<EdgeBrowserControl>(
        std::make_unique<FakeEnvironment>(&state_),
        base::BindLambdaForTesting([this] { ++readiness_changes_; }));
  }

  // Activates and lets the control endpoint say hello.
  void MakeReady() {
    control_->Activate(base::Seconds(5));
    EndpointRecord* endpoint = state_.Last(InternalRole::kEdgeControl);
    ASSERT_TRUE(endpoint);
    base::DictValue hello;
    hello.Set("protocol", 0);
    endpoint->Reply("Magican.hello", std::move(hello));
    ASSERT_TRUE(control_->IsReady());
  }

  Invocation MakeInvocation(std::string_view operation,
                            std::string_view execution = "run-1",
                            uint64_t epoch = 1,
                            base::Value payload = base::Value(
                                base::DictValue())) {
    const int64_t now = base::Time::Now().InMillisecondsSinceUnixEpoch();
    Invocation invocation{};
    invocation.session_id = "session";
    invocation.session_generation = 1;
    invocation.request_id = "request";
    invocation.idempotency_key = "key";
    invocation.capability = std::string(kBrowserControl);
    invocation.operation = std::string(operation);
    invocation.workspace_id = "desk";
    invocation.device_id = "device";
    invocation.capability_generation = 3;
    invocation.execution_id = std::string(execution);
    invocation.execution_epoch = epoch;
    invocation.deadline_ms = now + 30'000;
    invocation.grant_expires_at_ms = now + 30'000;
    invocation.max_request_bytes = 1024 * 1024;
    invocation.max_response_bytes = 8 * 1024 * 1024;
    invocation.payload = std::move(payload);
    return invocation;
  }

  std::unique_ptr<EdgeBrowserControl::CallHandle> Start(
      const Invocation& invocation,
      CallResult& result) {
    return control_->Start(
        kEngine, invocation,
        base::BindLambdaForTesting([&result](std::optional<base::Value> payload,
                                             std::string error) {
          result.done = true;
          result.payload = std::move(payload);
          result.error = std::move(error);
        }));
  }

  // The lane id the control endpoint was last asked to grant.
  std::string LastGrantedLane() {
    EndpointRecord* endpoint = state_.Last(InternalRole::kEdgeControl);
    std::vector<const base::DictValue*> grants =
        endpoint->Sent("Magican.grantLane");
    if (grants.empty()) {
      return std::string();
    }
    const std::string* lane =
        grants.back()->FindStringByDottedPath("params.lane");
    return lane ? *lane : std::string();
  }

  // Answers the last grant with `token` and the worker's hello.
  EndpointRecord* GrantAndConnect(std::string_view token = "secret-token") {
    EndpointRecord* control = state_.Last(InternalRole::kEdgeControl);
    base::DictValue grant;
    grant.Set("token", token);
    control->Reply("Magican.grantLane", std::move(grant));
    EndpointRecord* worker = state_.Last(InternalRole::kEdgeWorker);
    if (!worker) {
      return nullptr;
    }
    base::DictValue hello;
    hello.Set("protocol", 0);
    worker->Reply("Magican.hello", std::move(hello));
    return worker;
  }

  static constexpr std::string_view kEngine = "https://engine.example/";

  base::test::TaskEnvironment tasks_{
      base::test::TaskEnvironment::TimeSource::MOCK_TIME};
  EnvironmentState state_;
  int readiness_changes_ = 0;
  std::unique_ptr<EdgeBrowserControl> control_;
};

TEST_F(MagicanEdgeBrowserControlTest, ReadyOnlyWithControlHelloAndPinnedProfile) {
  EXPECT_FALSE(control_->IsReady());
  control_->Activate(base::Seconds(5));
  EndpointRecord* endpoint = state_.Last(InternalRole::kEdgeControl);
  ASSERT_TRUE(endpoint);
  const std::vector<const base::DictValue*> hello =
      endpoint->Sent("Magican.hello");
  ASSERT_EQ(1u, hello.size());
  EXPECT_EQ("magician", *hello[0]->FindStringByDottedPath("params.client"));
  EXPECT_TRUE(hello[0]->FindByDottedPath("params.lane")->is_none());
  EXPECT_FALSE(control_->IsReady());
  EXPECT_EQ(0, readiness_changes_);

  base::DictValue result;
  result.Set("protocol", 0);
  endpoint->Reply("Magican.hello", std::move(result));
  EXPECT_TRUE(control_->IsReady());
  EXPECT_EQ(1, readiness_changes_);

  state_.pinned = false;
  EXPECT_FALSE(control_->IsReady());
}

TEST_F(MagicanEdgeBrowserControlTest, RetriesWhileAutomationIsNotServing) {
  state_.automation_serving = false;
  control_->Activate(base::Seconds(5));
  EXPECT_TRUE(state_.endpoints.empty());
  state_.automation_serving = true;
  tasks_.FastForwardBy(base::Seconds(10));
  EXPECT_EQ(1u, state_.Count(InternalRole::kEdgeControl));
}

TEST_F(MagicanEdgeBrowserControlTest, NotReadyAnswersUnavailableLater) {
  CallResult result;
  auto handle = Start(MakeInvocation("command"), result);
  EXPECT_FALSE(result.done);
  tasks_.RunUntilIdle();
  EXPECT_TRUE(result.done);
  EXPECT_EQ(EdgeBrowserControl::kUnavailable, result.error);
  EXPECT_TRUE(state_.endpoints.empty());
}

// The token reaches only the scoped endpoint; one fresh lane per key.
TEST_F(MagicanEdgeBrowserControlTest, OneFreshLanePerKeyTokenOnlyToWorker) {
  MakeReady();
  CallResult first;
  auto first_handle = Start(MakeInvocation("command"), first);
  const std::string lane = LastGrantedLane();
  EXPECT_TRUE(base::StartsWith(lane, "magican-edge:")) << lane;
  EndpointRecord* worker = GrantAndConnect("secret-token");
  ASSERT_TRUE(worker);
  const std::vector<const base::DictValue*> hello =
      worker->Sent("Magican.hello");
  ASSERT_EQ(1u, hello.size());
  EXPECT_EQ("agent-browser", *hello[0]->FindStringByDottedPath("params.client"));
  EXPECT_EQ(lane, *hello[0]->FindStringByDottedPath("params.lane"));
  EXPECT_EQ("secret-token", *hello[0]->FindStringByDottedPath("params.token"));
  for (const base::DictValue& sent :
       state_.Last(InternalRole::kEdgeControl)->sent) {
    EXPECT_EQ(std::string::npos,
              base::WriteJson(sent)->find("secret-token"));
  }

  // The same key reuses the lane.
  CallResult second;
  auto second_handle = Start(MakeInvocation("command"), second);
  EXPECT_EQ(1u, state_.Count(InternalRole::kEdgeWorker));
  EXPECT_EQ(1u, control_->lane_count_for_testing());

  // Another execution gets another lane.
  CallResult other;
  auto other_handle = Start(MakeInvocation("command", "run-2"), other);
  EXPECT_NE(lane, LastGrantedLane());
  EXPECT_EQ(2u, control_->lane_count_for_testing());
  tasks_.RunUntilIdle();
  EXPECT_TRUE(first.done);
  EXPECT_TRUE(second.done);
}

TEST_F(MagicanEdgeBrowserControlTest, TargetsWithoutALaneCreatesNone) {
  MakeReady();
  CallResult result;
  auto handle = Start(MakeInvocation("targets"), result);
  tasks_.RunUntilIdle();
  ASSERT_TRUE(result.done);
  EXPECT_TRUE(result.error.empty());
  ASSERT_TRUE(result.payload && result.payload->is_list());
  EXPECT_TRUE(result.payload->GetList().empty());
  EXPECT_TRUE(
      state_.Last(InternalRole::kEdgeControl)->Sent("Magican.grantLane").empty());
}

// Epoch advance ends the earlier epoch's lane; an earlier epoch is refused.
TEST_F(MagicanEdgeBrowserControlTest, EpochAdvanceEndsTheEarlierLane) {
  MakeReady();
  CallResult first;
  auto first_handle = Start(MakeInvocation("command", "run-1", 1), first);
  const std::string old_lane = LastGrantedLane();
  GrantAndConnect();
  EndpointRecord* old_worker = state_.Last(InternalRole::kEdgeWorker);

  CallResult second;
  auto second_handle = Start(MakeInvocation("command", "run-1", 2), second);
  EXPECT_TRUE(old_worker->destroyed);
  EndpointRecord* control = state_.Last(InternalRole::kEdgeControl);
  ASSERT_EQ(1u, control->Sent("Magican.closeLane").size());
  EXPECT_EQ(old_lane, *control->Sent("Magican.closeLane")[0]
                           ->FindStringByDottedPath("params.lane"));
  EXPECT_EQ(false, control->Sent("Magican.closeLane")[0]
                       ->FindBoolByDottedPath("params.keepTabs"));
  ASSERT_EQ(1u, control->Sent("Magican.revokeLane").size());
  EXPECT_EQ(old_lane, *control->Sent("Magican.revokeLane")[0]
                           ->FindStringByDottedPath("params.lane"));
  EXPECT_NE(old_lane, LastGrantedLane());

  CallResult stale;
  auto stale_handle = Start(MakeInvocation("command", "run-1", 1), stale);
  tasks_.RunUntilIdle();
  EXPECT_EQ(EdgeBrowserControl::kStaleExecution, stale.error);
  EXPECT_EQ(1u, control_->lane_count_for_testing());
}

TEST_F(MagicanEdgeBrowserControlTest, CancelEndsTheLane) {
  MakeReady();
  CallResult running;
  const Invocation invocation = MakeInvocation("command");
  auto running_handle = Start(invocation, running);
  CallResult waiting;
  auto waiting_handle = Start(MakeInvocation("command"), waiting);
  const std::string lane = LastGrantedLane();

  control_->OnCancelled(kEngine, invocation);
  running_handle.reset();
  tasks_.RunUntilIdle();
  EXPECT_FALSE(running.done);
  EXPECT_EQ(EdgeBrowserControl::kLaneClosed, waiting.error);
  EXPECT_EQ(0u, control_->lane_count_for_testing());
  EndpointRecord* control = state_.Last(InternalRole::kEdgeControl);
  ASSERT_EQ(1u, control->Sent("Magican.revokeLane").size());
  EXPECT_EQ(lane, *control->Sent("Magican.revokeLane")[0]
                       ->FindStringByDottedPath("params.lane"));
  // A late grant for the ended lane opens nothing.
  GrantAndConnect();
  EXPECT_EQ(0u, state_.Count(InternalRole::kEdgeWorker));
}

TEST_F(MagicanEdgeBrowserControlTest, ExpiryEndsTheLaneAfterOneLease) {
  MakeReady();
  CallResult result;
  auto handle = Start(MakeInvocation("command"), result);
  GrantAndConnect();
  tasks_.RunUntilIdle();
  // The grant expires at +30 s; the lane lasts one 5 s lease longer.
  tasks_.FastForwardBy(base::Seconds(34));
  EXPECT_EQ(1u, control_->lane_count_for_testing());
  tasks_.FastForwardBy(base::Seconds(2));
  EXPECT_EQ(0u, control_->lane_count_for_testing());
  EXPECT_EQ(1u,
            state_.Last(InternalRole::kEdgeControl)->Sent("Magican.revokeLane")
                .size());
}

TEST_F(MagicanEdgeBrowserControlTest, WorkerCloseEndsTheLane) {
  MakeReady();
  CallResult result;
  auto handle = Start(MakeInvocation("command"), result);
  EndpointRecord* control = state_.Last(InternalRole::kEdgeControl);
  base::DictValue grant;
  grant.Set("token", "t");
  control->Reply("Magican.grantLane", std::move(grant));
  EndpointRecord* worker = state_.Last(InternalRole::kEdgeWorker);
  ASSERT_TRUE(worker);
  // Revoked or cut before it could say hello.
  std::move(worker->closed).Run();
  tasks_.RunUntilIdle();
  EXPECT_EQ(EdgeBrowserControl::kLaneClosed, result.error);
  EXPECT_EQ(0u, control_->lane_count_for_testing());
}

TEST_F(MagicanEdgeBrowserControlTest, DeactivateEndsEveryLaneAndTheControl) {
  MakeReady();
  CallResult one;
  auto one_handle = Start(MakeInvocation("command", "run-1"), one);
  CallResult two;
  auto two_handle = Start(MakeInvocation("command", "run-2"), two);
  EndpointRecord* control = state_.Last(InternalRole::kEdgeControl);
  control_->Deactivate();
  EXPECT_EQ(2u, control->Sent("Magican.revokeLane").size());
  EXPECT_TRUE(control->destroyed);
  EXPECT_FALSE(control_->IsReady());
  tasks_.RunUntilIdle();
  EXPECT_EQ(EdgeBrowserControl::kLaneClosed, one.error);
  EXPECT_EQ(EdgeBrowserControl::kLaneClosed, two.error);
}

// The server's side revokes the lanes of a control endpoint that went away;
// locally the lanes end and readiness drops.
TEST_F(MagicanEdgeBrowserControlTest, ControlCloseEndsLanesLocally) {
  MakeReady();
  CallResult result;
  auto handle = Start(MakeInvocation("command"), result);
  EndpointRecord* control = state_.Last(InternalRole::kEdgeControl);
  const int changes = readiness_changes_;
  std::move(control->closed).Run();
  EXPECT_FALSE(control_->IsReady());
  EXPECT_EQ(changes + 1, readiness_changes_);
  EXPECT_TRUE(control->Sent("Magican.revokeLane").empty());
  tasks_.RunUntilIdle();
  EXPECT_EQ(EdgeBrowserControl::kLaneClosed, result.error);
  // It opens again.
  tasks_.FastForwardBy(base::Seconds(10));
  EXPECT_EQ(2u, state_.Count(InternalRole::kEdgeControl));
}

TEST_F(MagicanEdgeBrowserControlTest, LaneAndCallLimits) {
  MakeReady();
  std::vector<std::unique_ptr<CallResult>> results;
  std::vector<std::unique_ptr<EdgeBrowserControl::CallHandle>> handles;
  for (size_t i = 0; i <= EdgeBrowserControl::kMaxLanes; ++i) {
    results.push_back(std::make_unique<CallResult>());
    handles.push_back(Start(
        MakeInvocation("command", "run-" + base::NumberToString(i)),
        *results.back()));
  }
  EXPECT_EQ(EdgeBrowserControl::kMaxLanes, control_->lane_count_for_testing());
  tasks_.RunUntilIdle();
  EXPECT_EQ(EdgeBrowserControl::kCapacity, results.back()->error);

  // run-0 has one call waiting; seven more fill it.
  for (size_t i = 1; i <= EdgeBrowserControl::kMaxCallsPerLane; ++i) {
    results.push_back(std::make_unique<CallResult>());
    handles.push_back(
        Start(MakeInvocation("command", "run-0"), *results.back()));
  }
  tasks_.RunUntilIdle();
  EXPECT_EQ(EdgeBrowserControl::kCapacity, results.back()->error);
  EXPECT_FALSE(results[results.size() - 2]->done);
}

TEST_F(MagicanEdgeBrowserControlTest, DroppingTheHandleDropsTheReply) {
  MakeReady();
  CallResult result;
  auto handle = Start(MakeInvocation("command"), result);
  handle.reset();
  GrantAndConnect();
  tasks_.RunUntilIdle();
  EXPECT_FALSE(result.done);
  EXPECT_EQ(1u, control_->lane_count_for_testing());
}

TEST_F(MagicanEdgeBrowserControlTest, DestructionClosesAndRevokesEveryLane) {
  MakeReady();
  CallResult result;
  auto handle = Start(MakeInvocation("command"), result);
  EndpointRecord* control = state_.Last(InternalRole::kEdgeControl);
  control_.reset();
  EXPECT_EQ(1u, control->Sent("Magican.closeLane").size());
  EXPECT_EQ(1u, control->Sent("Magican.revokeLane").size());
  EXPECT_TRUE(control->destroyed);
  handle.reset();
}

}  // namespace
}  // namespace magican::edge
