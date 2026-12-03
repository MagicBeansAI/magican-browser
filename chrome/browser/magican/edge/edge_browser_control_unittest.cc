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
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/automation/client_identity.h"
#include "chrome/browser/magican/automation/private_endpoint.h"
#include "chrome/browser/magican/edge/edge_cdp_tunnel.h"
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

  // Answers the last command sent with `method` with `message` plus its id.
  void Answer(std::string_view method, base::DictValue message) {
    std::vector<const base::DictValue*> matching = Sent(method);
    ASSERT_FALSE(matching.empty()) << method;
    message.Set("id", *matching.back()->FindInt("id"));
    Deliver(message);
  }

  // The last command sent with `method` whose `path` is `value`.
  const base::DictValue* FindSent(std::string_view method,
                                  std::string_view path,
                                  std::string_view value) const {
    const base::DictValue* found = nullptr;
    for (const base::DictValue* message : Sent(method)) {
      const std::string* field = message->FindStringByDottedPath(path);
      if (field && *field == value) {
        found = message;
      }
    }
    return found;
  }

  // Answers `command` (one of this endpoint's commands) with `message`.
  void AnswerMessage(const base::DictValue* command, base::DictValue message) {
    ASSERT_TRUE(command);
    message.Set("id", *command->FindInt("id"));
    Deliver(message);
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
    std::optional<base::DictValue> parsed =
        base::JSONReader::ReadDict(message, base::JSON_PARSE_RFC);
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
                            base::Value payload = base::Value(base::DictValue()),
                            std::string_view idempotency_key = "key") {
    const int64_t now = base::Time::Now().InMillisecondsSinceUnixEpoch();
    Invocation invocation{};
    invocation.session_id = "session";
    invocation.session_generation = 1;
    invocation.request_id = "request";
    invocation.idempotency_key = idempotency_key;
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

// C1, 2 Dec 19:50: a cancelled call (EdgeService erases it, destroying its
// handle) fails alone; the lane and its other calls stay.
TEST_F(MagicanEdgeBrowserControlTest, CancelFailsOnlyThatCall) {
  MakeReady();
  CallResult cancelled;
  auto cancelled_handle = Start(MakeInvocation("command"), cancelled);
  CallResult waiting;
  auto waiting_handle = Start(MakeInvocation("command"), waiting);

  cancelled_handle.reset();
  GrantAndConnect();
  tasks_.RunUntilIdle();
  EXPECT_FALSE(cancelled.done);
  EXPECT_TRUE(waiting.done);
  EXPECT_NE(EdgeBrowserControl::kLaneClosed, waiting.error);
  EXPECT_EQ(1u, control_->lane_count_for_testing());
  EndpointRecord* control = state_.Last(InternalRole::kEdgeControl);
  EXPECT_TRUE(control->Sent("Magican.closeLane").empty());
  EXPECT_TRUE(control->Sent("Magican.revokeLane").empty());
}

// A lane ended while its grant was on its way opens no scoped endpoint when
// the grant comes back: its close and revoke followed the grant in order.
TEST_F(MagicanEdgeBrowserControlTest, LateGrantOfAnEndedLaneOpensNothing) {
  MakeReady();
  CallResult first;
  auto first_handle = Start(MakeInvocation("command", "run-1", 1), first);
  const std::string ended = LastGrantedLane();
  CallResult second;
  auto second_handle = Start(MakeInvocation("command", "run-1", 2), second);
  EndpointRecord* control = state_.Last(InternalRole::kEdgeControl);
  ASSERT_EQ(1u, control->Sent("Magican.revokeLane").size());
  control->AnswerMessage(
      control->FindSent("Magican.grantLane", "params.lane", ended),
      [] {
        base::DictValue message;
        message.Set("result", base::DictValue().Set("token", "t"));
        return message;
      }());
  EXPECT_EQ(0u, state_.Count(InternalRole::kEdgeWorker));
  tasks_.RunUntilIdle();
  EXPECT_EQ(EdgeBrowserControl::kLaneClosed, first.error);
}

// X3 r1 I1: the epoch fence holds without a lane: a newer epoch seen only
// through a lane-free `targets` still refuses the older one, and the fence
// outlives the lanes.
TEST_F(MagicanEdgeBrowserControlTest, EpochFenceHoldsWithoutALane) {
  MakeReady();
  CallResult listed;
  auto list_handle = Start(MakeInvocation("targets", "run-1", 2), listed);
  CallResult stale;
  auto stale_handle = Start(MakeInvocation("command", "run-1", 1), stale);
  tasks_.RunUntilIdle();
  EXPECT_TRUE(listed.error.empty());
  EXPECT_EQ(EdgeBrowserControl::kStaleExecution, stale.error);
  EXPECT_TRUE(
      state_.Last(InternalRole::kEdgeControl)->Sent("Magican.grantLane").empty());

  // A lane of epoch 3 that then ends (here, the session resets) leaves the
  // fence at 3.
  CallResult third;
  auto third_handle = Start(MakeInvocation("command", "run-1", 3), third);
  EXPECT_EQ(1u, control_->lane_count_for_testing());
  control_->Deactivate();
  MakeReady();
  CallResult older;
  auto older_handle = Start(MakeInvocation("command", "run-1", 2), older);
  tasks_.RunUntilIdle();
  EXPECT_EQ(EdgeBrowserControl::kStaleExecution, older.error);
  EXPECT_EQ(0u, control_->lane_count_for_testing());
}

// X3 r1 I6: the server's execution_cancel ends that execution's lane and
// refuses its epoch afterwards; a later epoch is a new run.
TEST_F(MagicanEdgeBrowserControlTest, ExecutionCancelEndsTheLaneAndFences) {
  MakeReady();
  CallResult running;
  auto running_handle = Start(MakeInvocation("command", "run-1", 1), running);
  CallResult other;
  auto other_handle = Start(MakeInvocation("command", "run-2", 1), other);
  const std::string other_lane = LastGrantedLane();
  ASSERT_EQ(2u, control_->lane_count_for_testing());

  control_->CancelExecution(kEngine, "desk", "device", "run-1", 1);
  EXPECT_EQ(1u, control_->lane_count_for_testing());
  EndpointRecord* control = state_.Last(InternalRole::kEdgeControl);
  ASSERT_EQ(1u, control->Sent("Magican.revokeLane").size());
  EXPECT_NE(other_lane, *control->Sent("Magican.revokeLane")[0]
                             ->FindStringByDottedPath("params.lane"));
  tasks_.RunUntilIdle();
  EXPECT_EQ(EdgeBrowserControl::kLaneClosed, running.error);
  EXPECT_FALSE(other.done);

  CallResult again;
  auto again_handle = Start(MakeInvocation("command", "run-1", 1), again);
  tasks_.RunUntilIdle();
  EXPECT_EQ(EdgeBrowserControl::kStaleExecution, again.error);
  CallResult next;
  auto next_handle = Start(MakeInvocation("command", "run-1", 2), next);
  EXPECT_EQ(2u, control_->lane_count_for_testing());

  // Another device's or engine's cancel touches nothing here.
  control_->CancelExecution(kEngine, "desk", "device-two", "run-2", 1);
  control_->CancelExecution("https://other.example/", "desk", "device",
                            "run-2", 1);
  EXPECT_EQ(2u, control_->lane_count_for_testing());
}

// X3 r2 I1: lane-free traffic on many executions never evicts the fence of
// an execution whose lane is live.
TEST_F(MagicanEdgeBrowserControlTest, LiveLaneFenceSurvivesCatalogTraffic) {
  MakeReady();
  CallResult live;
  auto live_handle = Start(MakeInvocation("command", "run-live", 2), live);
  ASSERT_EQ(1u, control_->lane_count_for_testing());
  for (size_t i = 0; i < 2 * EdgeBrowserControl::kMaxExecutions; ++i) {
    CallResult listed;
    auto handle = Start(
        MakeInvocation("targets", "run-" + base::NumberToString(i), 1), listed);
  }
  tasks_.RunUntilIdle();
  CallResult stale;
  auto stale_handle = Start(MakeInvocation("command", "run-live", 1), stale);
  tasks_.RunUntilIdle();
  EXPECT_EQ(EdgeBrowserControl::kStaleExecution, stale.error);
  EXPECT_EQ(1u, control_->lane_count_for_testing());
  EXPECT_FALSE(live.done);
}

// X3 r3 I3: grant times are the server's. A browser clock an hour behind
// still ends the lane one lease after the grant, as the server reckons it.
TEST_F(MagicanEdgeBrowserControlTest, ServerClockOffsetGovernsLaneExpiry) {
  constexpr int64_t kServerAhead = 3'600'000;
  control_->Activate(base::Seconds(5), kServerAhead);
  EndpointRecord* endpoint = state_.Last(InternalRole::kEdgeControl);
  ASSERT_TRUE(endpoint);
  endpoint->Reply("Magican.hello", base::DictValue().Set("protocol", 0));
  ASSERT_TRUE(control_->IsReady());

  Invocation invocation = MakeInvocation("command");
  invocation.deadline_ms += kServerAhead;
  invocation.grant_expires_at_ms += kServerAhead;
  CallResult result;
  auto handle = Start(invocation, result);
  GrantAndConnect();
  tasks_.RunUntilIdle();
  tasks_.FastForwardBy(base::Seconds(34));
  EXPECT_EQ(1u, control_->lane_count_for_testing());
  tasks_.FastForwardBy(base::Seconds(2));
  EXPECT_EQ(0u, control_->lane_count_for_testing());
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


// Gap 5 tunnel: the remote engine's handles only; the lane's own targets.
class MagicanEdgeBrowserTunnelTest : public MagicanEdgeBrowserControlTest {
 protected:
  // A ready lane for run-1, with one listed target REAL-1.
  void SetUp() override {
    MagicanEdgeBrowserControlTest::SetUp();
    MakeReady();
    CallResult first;
    auto handle = Start(Command(R"({"target":"browser",)"
                                R"("method":"Target.getTargets"})"),
                        first);
    worker_ = GrantAndConnect();
    ASSERT_TRUE(worker_);
    tasks_.RunUntilIdle();
    worker_->Answer("Target.getTargets", Result(R"({"targetInfos":[)"
                                                R"({"targetId":"REAL-1",)"
                                                R"("type":"page","title":"A",)"
                                                R"("url":"https://a.test/"}]})"));
    tasks_.RunUntilIdle();
    ASSERT_TRUE(first.done);
    ASSERT_TRUE(first.payload);
    const base::ListValue* infos =
        first.payload->GetDict().FindListByDottedPath("result.targetInfos");
    ASSERT_TRUE(infos && infos->size() == 1u);
    target_ = *(*infos)[0].GetDict().FindString("targetId");
    EXPECT_NE("REAL-1", target_);
  }

  Invocation Command(std::string_view json, std::string_view key = "key") {
    return MakeInvocation("command", "run-1", 1,
                          *base::JSONReader::Read(json, base::JSON_PARSE_RFC),
                          key);
  }

  static base::DictValue Result(std::string_view json) {
    base::DictValue message;
    message.Set("result",
                *base::JSONReader::Read(json, base::JSON_PARSE_RFC));
    return message;
  }

  static std::string Json(const base::Value& value) {
    return base::WriteJson(value).value_or("");
  }

  raw_ptr<EndpointRecord> worker_ = nullptr;
  std::string target_;
};

TEST_F(MagicanEdgeBrowserTunnelTest, PageCommandAttachesSendsAndDetaches) {
  CallResult result;
  auto handle = Start(Command(base::StrCat(
                          {R"({"target":"page","target_id":")", target_,
                           R"(","method":"Runtime.evaluate",)",
                           R"("params":{"expression":"1"}})"}),
                          "evaluate"),
                      result);
  tasks_.RunUntilIdle();
  const auto attach = worker_->Sent("Target.attachToTarget");
  ASSERT_EQ(1u, attach.size());
  EXPECT_EQ("REAL-1", *attach[0]->FindStringByDottedPath("params.targetId"));
  EXPECT_EQ(true, attach[0]->FindBoolByDottedPath("params.flatten"));
  worker_->Answer("Target.attachToTarget", Result(R"({"sessionId":"S-1"})"));

  const auto evaluate = worker_->Sent("Runtime.evaluate");
  ASSERT_EQ(1u, evaluate.size());
  EXPECT_EQ("S-1", *evaluate[0]->FindString("sessionId"));
  EXPECT_EQ("1", *evaluate[0]->FindStringByDottedPath("params.expression"));
  base::DictValue reply = Result(R"({"result":{"type":"number","value":1}})");
  reply.Set("sessionId", "S-1");
  worker_->Answer("Runtime.evaluate", std::move(reply));

  const auto detach = worker_->Sent("Target.detachFromTarget");
  ASSERT_EQ(1u, detach.size());
  EXPECT_EQ("S-1", *detach[0]->FindStringByDottedPath("params.sessionId"));
  tasks_.RunUntilIdle();
  ASSERT_TRUE(result.done);
  EXPECT_TRUE(result.error.empty());
  EXPECT_EQ(R"({"id":1,"result":{"result":{"type":"number","value":1}}})",
            Json(*result.payload));
}

TEST_F(MagicanEdgeBrowserTunnelTest, BrowserCommandsTranslateHandles) {
  CallResult created;
  auto create = Start(Command(R"({"target":"browser",)"
                              R"("method":"Target.createTarget",)"
                              R"("params":{"url":"https://b.test/"}})",
                              "create"),
                      created);
  tasks_.RunUntilIdle();
  EXPECT_EQ("https://b.test/",
            *worker_->Sent("Target.createTarget")[0]->FindStringByDottedPath(
                "params.url"));
  worker_->Answer("Target.createTarget", Result(R"({"targetId":"REAL-2"})"));
  tasks_.RunUntilIdle();
  ASSERT_TRUE(created.payload);
  const std::string new_target =
      *created.payload->GetDict().FindStringByDottedPath("result.targetId");
  EXPECT_NE("REAL-2", new_target);

  CallResult closed;
  auto close = Start(Command(base::StrCat({R"({"target":"browser",)",
                                           R"("method":"Target.closeTarget",)",
                                           R"("params":{"targetId":")",
                                           new_target, R"("}})"}),
                             "close"),
                     closed);
  tasks_.RunUntilIdle();
  EXPECT_EQ("REAL-2",
            *worker_->Sent("Target.closeTarget")[0]->FindStringByDottedPath(
                "params.targetId"));
}

TEST_F(MagicanEdgeBrowserTunnelTest, UnknownOrForeignHandleNamesNothing) {
  CallResult result;
  auto handle = Start(Command(R"({"target":"page","target_id":"mh-0000",)"
                              R"("method":"Page.navigate","params":{}})",
                              "foreign"),
                      result);
  tasks_.RunUntilIdle();
  EXPECT_TRUE(worker_->Sent("Target.attachToTarget").empty());
  ASSERT_TRUE(result.payload);
  EXPECT_EQ(R"({"error":{"code":-32000,"message":"invalid targetId"},"id":1})",
            Json(*result.payload));

  // A real ID the remote never had is not a handle either.
  CallResult real;
  auto real_handle = Start(Command(R"({"target":"page","target_id":"REAL-1",)"
                                   R"("method":"Page.navigate","params":{}})",
                                   "real"),
                           real);
  tasks_.RunUntilIdle();
  EXPECT_TRUE(worker_->Sent("Target.attachToTarget").empty());
}

TEST_F(MagicanEdgeBrowserTunnelTest, BrowserLevelAttachIsOneShot) {
  CallResult result;
  auto handle = Start(Command(base::StrCat({R"({"target":"browser",)",
                                            R"("method":"Target.attachToTarget",)",
                                            R"("params":{"targetId":")",
                                            target_, R"(","flatten":true}})"}),
                              "attach"),
                      result);
  tasks_.RunUntilIdle();
  worker_->Answer("Target.attachToTarget", Result(R"({"sessionId":"S-9"})"));
  const auto detach = worker_->Sent("Target.detachFromTarget");
  ASSERT_EQ(1u, detach.size());
  EXPECT_EQ("S-9", *detach[0]->FindStringByDottedPath("params.sessionId"));
  tasks_.RunUntilIdle();
  ASSERT_TRUE(result.payload);
  EXPECT_EQ(std::string::npos, Json(*result.payload).find("S-9"));
}

TEST_F(MagicanEdgeBrowserTunnelTest, LateAttachIsStillDetached) {
  CallResult result;
  auto handle = Start(Command(base::StrCat({R"({"target":"page","target_id":")",
                                            target_,
                                            R"(","method":"Page.reload"})"}),
                              "late"),
                      result);
  tasks_.RunUntilIdle();
  ASSERT_EQ(1u, worker_->Sent("Target.attachToTarget").size());
  tasks_.FastForwardBy(base::Seconds(31));
  EXPECT_EQ(kDeadlineExceeded, result.error);
  // A per-call timeout fails only that call (C1 19:50).
  EXPECT_EQ(1u, control_->lane_count_for_testing());
  EXPECT_TRUE(state_.Last(InternalRole::kEdgeControl)
                  ->Sent("Magican.revokeLane")
                  .empty());
  worker_->Answer("Target.attachToTarget", Result(R"({"sessionId":"S-2"})"));
  EXPECT_TRUE(worker_->Sent("Page.reload").empty());
  const auto detach = worker_->Sent("Target.detachFromTarget");
  ASSERT_EQ(1u, detach.size());
  EXPECT_EQ("S-2", *detach[0]->FindStringByDottedPath("params.sessionId"));
}

TEST_F(MagicanEdgeBrowserTunnelTest, ReplayGetsThePriorOutcome) {
  const std::string json =
      R"({"target":"browser","method":"Target.createTarget",)"
      R"("params":{"url":"https://c.test/"}})";
  CallResult first;
  auto first_handle = Start(Command(json, "once"), first);
  tasks_.RunUntilIdle();
  worker_->Answer("Target.createTarget", Result(R"({"targetId":"REAL-3"})"));
  tasks_.RunUntilIdle();
  ASSERT_TRUE(first.payload);

  CallResult replay;
  auto replay_handle = Start(Command(json, "once"), replay);
  tasks_.RunUntilIdle();
  EXPECT_EQ(1u, worker_->Sent("Target.createTarget").size());
  ASSERT_TRUE(replay.payload);
  EXPECT_EQ(*first.payload, *replay.payload);
}

TEST_F(MagicanEdgeBrowserTunnelTest, BadPayloadIsRefusedWithTheLegacyCode) {
  CallResult result;
  auto handle =
      Start(Command(R"({"target":"page","method":"Page.reload"})", "bad"),
            result);
  tasks_.RunUntilIdle();
  EXPECT_EQ("browser_target_required", result.error);
}

TEST_F(MagicanEdgeBrowserTunnelTest, VersionAndHealthNeedNoLane) {
  CallResult version;
  auto version_handle = Start(MakeInvocation("version", "run-9"), version);
  EndpointRecord* control = state_.Last(InternalRole::kEdgeControl);
  control->Answer("Browser.getVersion",
                  Result(R"({"product":"Chrome/magicutor-bridge",)"
                         R"("protocolVersion":"1.3",)"
                         R"("userAgent":"magicutor-cdp-proxy"})"));
  tasks_.RunUntilIdle();
  ASSERT_TRUE(version.payload);
  EXPECT_EQ("1.3", *version.payload->GetDict().FindString("Protocol-Version"));
  EXPECT_FALSE(version.payload->GetDict().Find("webSocketDebuggerUrl"));

  CallResult health;
  auto health_handle = Start(MakeInvocation("health", "run-9"), health);
  tasks_.RunUntilIdle();
  ASSERT_TRUE(health.payload);
  EXPECT_EQ("native", *health.payload->GetDict().FindString("transport"));
  EXPECT_EQ(1u, control_->lane_count_for_testing());
}


// C1, 2 Dec 19:50: calls on one target run one at a time; calls on
// different targets of the lane run in parallel.
TEST_F(MagicanEdgeBrowserTunnelTest, SerializesPerTargetNotPerLane) {
  CallResult created;
  auto create = Start(Command(R"({"target":"browser",)"
                              R"("method":"Target.createTarget",)"
                              R"("params":{"url":"https://b.test/"}})",
                              "create"),
                      created);
  tasks_.RunUntilIdle();
  worker_->Answer("Target.createTarget", Result(R"({"targetId":"REAL-2"})"));
  tasks_.RunUntilIdle();
  ASSERT_TRUE(created.payload);
  const std::string second_target =
      *created.payload->GetDict().FindStringByDottedPath("result.targetId");

  auto page = [&](const std::string& target, std::string_view key) {
    return Command(base::StrCat({R"({"target":"page","target_id":")", target,
                                 R"(","method":"Page.reload"})"}),
                   key);
  };
  CallResult first;
  auto first_handle = Start(page(target_, "a1"), first);
  CallResult again;
  auto again_handle = Start(page(target_, "a2"), again);
  CallResult other;
  auto other_handle = Start(page(second_target, "b1"), other);
  tasks_.RunUntilIdle();
  // One attach per target: the second call on REAL-1 waits.
  ASSERT_EQ(2u, worker_->Sent("Target.attachToTarget").size());
  ASSERT_TRUE(worker_->FindSent("Target.attachToTarget", "params.targetId",
                                "REAL-1"));
  ASSERT_TRUE(worker_->FindSent("Target.attachToTarget", "params.targetId",
                                "REAL-2"));

  worker_->AnswerMessage(worker_->FindSent("Target.attachToTarget",
                                           "params.targetId", "REAL-1"),
                         Result(R"({"sessionId":"S-A1"})"));
  worker_->AnswerMessage(
      worker_->FindSent("Page.reload", "sessionId", "S-A1"), Result("{}"));
  tasks_.RunUntilIdle();
  EXPECT_TRUE(first.done);
  EXPECT_FALSE(other.done);
  // Only now does the second call on REAL-1 attach, after the first
  // detached.
  ASSERT_TRUE(worker_->FindSent("Target.detachFromTarget", "params.sessionId",
                                "S-A1"));
  EXPECT_EQ(3u, worker_->Sent("Target.attachToTarget").size());
  EXPECT_FALSE(again.done);

  // REAL-2's call was running in parallel all along.
  worker_->AnswerMessage(worker_->FindSent("Target.attachToTarget",
                                           "params.targetId", "REAL-2"),
                         Result(R"({"sessionId":"S-B1"})"));
  worker_->AnswerMessage(
      worker_->FindSent("Page.reload", "sessionId", "S-B1"), Result("{}"));
  tasks_.RunUntilIdle();
  EXPECT_TRUE(other.done);
}

// C1, 2 Dec 19:50: a cancelled page call detaches its own session and drops
// its late reply; the lane and its other calls carry on.
TEST_F(MagicanEdgeBrowserTunnelTest, CancelledCallDetachesOnlyItsSession) {
  CallResult result;
  auto handle = Start(Command(base::StrCat({R"({"target":"page","target_id":")",
                                            target_,
                                            R"(","method":"Page.reload"})"}),
                              "cancelled"),
                      result);
  tasks_.RunUntilIdle();
  worker_->Answer("Target.attachToTarget", Result(R"({"sessionId":"S-C"})"));
  ASSERT_TRUE(worker_->FindSent("Page.reload", "sessionId", "S-C"));

  handle.reset();
  ASSERT_TRUE(worker_->FindSent("Target.detachFromTarget", "params.sessionId",
                                "S-C"));
  worker_->AnswerMessage(worker_->FindSent("Page.reload", "sessionId", "S-C"),
                         Result("{}"));
  tasks_.RunUntilIdle();
  EXPECT_FALSE(result.done);
  EXPECT_EQ(1u, control_->lane_count_for_testing());

  // The same target is free again.
  CallResult next;
  auto next_handle = Start(
      Command(base::StrCat({R"({"target":"page","target_id":")", target_,
                            R"(","method":"Page.reload"})"}),
              "next"),
      next);
  tasks_.RunUntilIdle();
  EXPECT_EQ(2u, worker_->Sent("Target.attachToTarget").size());
}

// X3 r1 I2: a call cancelled while its attach is on its way keeps its target
// until that attach resolves and its session is detached; only then may the
// next call on the target attach.
TEST_F(MagicanEdgeBrowserTunnelTest, CancelledAttachHoldsTheTargetUntilClean) {
  auto reload = [&](std::string_view key) {
    return Command(base::StrCat({R"({"target":"page","target_id":")", target_,
                                 R"(","method":"Page.reload"})"}),
                   key);
  };
  CallResult first;
  auto first_handle = Start(reload("first"), first);
  tasks_.RunUntilIdle();
  ASSERT_EQ(1u, worker_->Sent("Target.attachToTarget").size());
  first_handle.reset();

  CallResult second;
  auto second_handle = Start(reload("second"), second);
  tasks_.RunUntilIdle();
  EXPECT_EQ(1u, worker_->Sent("Target.attachToTarget").size());

  worker_->AnswerMessage(worker_->Sent("Target.attachToTarget")[0],
                         Result(R"({"sessionId":"S-LATE"})"));
  const size_t detach_at = worker_->sent.size() - 1;
  EXPECT_EQ("Target.detachFromTarget",
            *worker_->sent[detach_at].FindString("method"));
  EXPECT_EQ("S-LATE",
            *worker_->sent[detach_at].FindStringByDottedPath("params.sessionId"));
  tasks_.RunUntilIdle();
  // The next attach follows the detach.
  ASSERT_EQ(2u, worker_->Sent("Target.attachToTarget").size());
  EXPECT_EQ("Target.attachToTarget",
            *worker_->sent[detach_at + 1].FindString("method"));
  EXPECT_TRUE(worker_->Sent("Page.reload").empty());
  EXPECT_EQ(1u, control_->lane_count_for_testing());
}

// X3 r1 I2: an attach that never answers cannot hold the target forever: the
// lane ends, which closes every session it has.
TEST_F(MagicanEdgeBrowserTunnelTest, UnansweredCancelledAttachEndsTheLane) {
  CallResult result;
  auto handle = Start(Command(base::StrCat({R"({"target":"page","target_id":")",
                                            target_,
                                            R"(","method":"Page.reload"})"}),
                              "stuck"),
                      result);
  tasks_.RunUntilIdle();
  handle.reset();
  tasks_.FastForwardBy(EdgeBrowserControl::kAttachCleanupTimeout -
                       base::Milliseconds(1));
  EXPECT_EQ(1u, control_->lane_count_for_testing());
  tasks_.FastForwardBy(base::Milliseconds(1));
  EXPECT_EQ(0u, control_->lane_count_for_testing());
}

// X3 r1 I3: an attach reply handled after the call's deadline, with the
// deadline timer still pending, sends no command; its session is detached.
TEST_F(MagicanEdgeBrowserTunnelTest, AttachAfterTheDeadlineSendsNothing) {
  CallResult result;
  auto handle = Start(Command(base::StrCat({R"({"target":"page","target_id":")",
                                            target_,
                                            R"(","method":"Page.reload"})"}),
                              "late"),
                      result);
  tasks_.RunUntilIdle();
  // The wall clock passes the deadline; no task runs.
  tasks_.AdvanceClock(base::Seconds(31));
  worker_->Answer("Target.attachToTarget", Result(R"({"sessionId":"S-D"})"));
  EXPECT_TRUE(worker_->Sent("Page.reload").empty());
  ASSERT_TRUE(worker_->FindSent("Target.detachFromTarget", "params.sessionId",
                                "S-D"));
  tasks_.RunUntilIdle();
  EXPECT_EQ(kDeadlineExceeded, result.error);
}

// X3 r1 I4: a by-value page result keeps its own targetId and sessionId.
TEST_F(MagicanEdgeBrowserTunnelTest, PageDataIsNotTranslated) {
  CallResult result;
  auto handle = Start(Command(base::StrCat(
                          {R"({"target":"page","target_id":")", target_,
                           R"(","method":"Runtime.evaluate","params":)",
                           R"({"expression":")", target_, R"("}})"}),
                          "data"),
                      result);
  tasks_.RunUntilIdle();
  worker_->Answer("Target.attachToTarget", Result(R"({"sessionId":"S-V"})"));
  EXPECT_EQ(target_, *worker_->Sent("Runtime.evaluate")[0]
                          ->FindStringByDottedPath("params.expression"));
  worker_->Answer("Runtime.evaluate",
                  Result(R"({"result":{"type":"object","value":)"
                         R"({"targetId":"REAL-1","sessionId":"S-V"}}})"));
  tasks_.RunUntilIdle();
  ASSERT_TRUE(result.payload);
  EXPECT_EQ("REAL-1", *result.payload->GetDict().FindStringByDottedPath(
                          "result.result.value.targetId"));
}

// X3 r2 I2: retired calls whose attach is still out count against the
// lane's cap; distinct-target work resumes as each cleanup resolves.
TEST_F(MagicanEdgeBrowserTunnelTest, PendingAttachCleanupsCountAgainstTheCap) {
  CallResult listed;
  auto list_handle = Start(MakeInvocation("targets"), listed);
  tasks_.RunUntilIdle();
  std::string infos = R"({"targetInfos":[)";
  for (size_t i = 0; i < EdgeBrowserControl::kMaxCallsPerLane; ++i) {
    infos += base::StrCat({i ? "," : "", R"({"targetId":"REAL-T)",
                           base::NumberToString(i), R"(","type":"page"})"});
  }
  infos += "]}";
  worker_->Answer("Target.getTargets", Result(infos));
  tasks_.RunUntilIdle();
  ASSERT_TRUE(listed.payload && listed.payload->is_list());
  ASSERT_EQ(EdgeBrowserControl::kMaxCallsPerLane,
            listed.payload->GetList().size());

  std::vector<std::unique_ptr<CallResult>> results;
  std::vector<std::unique_ptr<EdgeBrowserControl::CallHandle>> handles;
  for (const base::Value& target : listed.payload->GetList()) {
    results.push_back(std::make_unique<CallResult>());
    handles.push_back(Start(
        Command(base::StrCat({R"({"target":"page","target_id":")",
                              *target.GetDict().FindString("id"),
                              R"(","method":"Page.reload"})"}),
                base::StrCat({"k", *target.GetDict().FindString("id")})),
        *results.back()));
  }
  tasks_.RunUntilIdle();
  ASSERT_EQ(EdgeBrowserControl::kMaxCallsPerLane,
            worker_->Sent("Target.attachToTarget").size());
  // Cancelled with every attach still out.
  handles.clear();

  CallResult blocked;
  auto blocked_handle = Start(
      Command(base::StrCat({R"({"target":"page","target_id":")", target_,
                            R"(","method":"Page.reload"})"}),
              "blocked"),
      blocked);
  tasks_.RunUntilIdle();
  EXPECT_EQ(EdgeBrowserControl::kCapacity, blocked.error);

  // One cleanup resolves: room for one more call.
  worker_->AnswerMessage(worker_->FindSent("Target.attachToTarget",
                                           "params.targetId", "REAL-T0"),
                         Result(R"({"sessionId":"S-T0"})"));
  CallResult next;
  auto next_handle = Start(
      Command(base::StrCat({R"({"target":"page","target_id":")", target_,
                            R"(","method":"Page.reload"})"}),
              "next"),
      next);
  tasks_.RunUntilIdle();
  EXPECT_NE(EdgeBrowserControl::kCapacity, next.error);
  EXPECT_TRUE(worker_->FindSent("Target.attachToTarget", "params.targetId",
                                "REAL-1"));
}

// X3 r3 I2: a snapshot in flight keeps its target's alias even while a
// concurrent browser-level call fills the lane's handle table.
TEST_F(MagicanEdgeBrowserTunnelTest, InFlightSnapshotKeepsItsAlias) {
  CallResult snapshot;
  auto snapshot_handle = Start(
      Command(base::StrCat({R"({"target":"page","target_id":")", target_,
                            R"(","method":"DOMSnapshot.captureSnapshot",)",
                            R"("params":{"computedStyles":[]}})"}),
              "snapshot"),
      snapshot);
  tasks_.RunUntilIdle();
  worker_->Answer("Target.attachToTarget", Result(R"({"sessionId":"S-SN"})"));
  ASSERT_EQ(1u, worker_->Sent("DOMSnapshot.captureSnapshot").size());

  // Meanwhile, on the browser key, a listing mints more handles than the
  // table holds.
  CallResult listed;
  auto list_handle = Start(MakeInvocation("targets"), listed);
  tasks_.RunUntilIdle();
  std::string infos = R"({"targetInfos":[)";
  for (size_t i = 0; i < HandleTable::kMaxHandles + 64; ++i) {
    infos += base::StrCat({i ? "," : "", R"({"targetId":"REAL-X)",
                           base::NumberToString(i), R"(","type":"page"})"});
  }
  infos += "]}";
  worker_->Answer("Target.getTargets", Result(infos));
  tasks_.RunUntilIdle();
  ASSERT_TRUE(listed.payload);

  worker_->Answer("DOMSnapshot.captureSnapshot",
                  Result(R"({"documents":[{"frameId":0}],)"
                         R"("strings":["REAL-1"]})"));
  tasks_.RunUntilIdle();
  ASSERT_TRUE(snapshot.payload);
  EXPECT_EQ(target_, (*snapshot.payload->GetDict().FindListByDottedPath(
                         "result.strings"))[0]
                         .GetString());
  EXPECT_EQ(std::string::npos, Json(*snapshot.payload).find("REAL-1"));
}

// X3 r4 I1: an offset biased by the session frame's latency (server time
// seemingly behind) never lets a call run past its grant's own deadline.
TEST_F(MagicanEdgeBrowserTunnelTest, ClockOffsetNeverExtendsADeadline) {
  control_->Activate(base::Seconds(5), /*server_clock_offset_ms=*/-2000);
  CallResult result;
  auto handle = Start(Command(base::StrCat({R"({"target":"page","target_id":")",
                                            target_,
                                            R"(","method":"Page.reload"})"}),
                              "skewed"),
                      result);
  tasks_.RunUntilIdle();
  // Past the grant's deadline (+30 s), inside the shifted one (+32 s).
  tasks_.AdvanceClock(base::Seconds(31));
  worker_->Answer("Target.attachToTarget", Result(R"({"sessionId":"S-K"})"));
  EXPECT_TRUE(worker_->Sent("Page.reload").empty());
  tasks_.RunUntilIdle();
  EXPECT_EQ(kDeadlineExceeded, result.error);
}

// Gap 5 readiness: the advertised descriptor keeps the legacy operations and
// limits, so the server's callers need no change beyond the name.
TEST(MagicanEdgeBrowserControlDescriptorTest, LegacyOperationsAndLimits) {
  const Capability capability = EdgeBrowserControl::Descriptor(7);
  EXPECT_EQ(kBrowserControl, capability.name);
  EXPECT_EQ(7u, capability.generation);
  EXPECT_EQ((std::vector<std::string>{"command", "health", "targets",
                                      "version"}),
            capability.operations);
  EXPECT_EQ(1024u * 1024u, capability.max_request_bytes);
  EXPECT_EQ(8u * 1024u * 1024u, capability.max_response_bytes);
  EXPECT_EQ(8, capability.max_in_flight);
  for (const std::string& operation : capability.operations) {
    EXPECT_TRUE(IsOperationToken(operation)) << operation;
  }
}

TEST(MagicanEdgeBrowserControlDescriptorTest, FenceOverrideIsScoped) {
  const bool compiled = EdgeBrowserControl::RunEndFencePresent();
  {
    auto on = EdgeBrowserControl::OverrideRunEndFenceForTesting(true);
    EXPECT_TRUE(EdgeBrowserControl::RunEndFencePresent());
  }
  {
    auto off = EdgeBrowserControl::OverrideRunEndFenceForTesting(false);
    EXPECT_FALSE(EdgeBrowserControl::RunEndFencePresent());
  }
  EXPECT_EQ(compiled, EdgeBrowserControl::RunEndFencePresent());
}

}  // namespace
}  // namespace magican::edge
