// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_controller.h"

#include <optional>
#include <vector>

#include "base/functional/bind.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "chrome/browser/magican/automation/lane_registry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/test/test_renderer_host.h"
#include "testing/gmock/include/gmock/gmock.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::wheel {
namespace {

using automation::Control;
using automation::ExecutionControlAction;
using automation::LaneRunStatus;
using automation::LaneStatus;
using automation::TabKey;
using testing::ElementsAre;

constexpr TabKey kTab = 1;
constexpr TabKey kOtherTab = 2;
constexpr char kLane[] = "lane";

WheelChanged Record(std::vector<WheelSnapshot>& updates) {
  return base::BindRepeating(
      [](std::vector<WheelSnapshot>* updates, WheelSnapshot snapshot) {
        updates->push_back(snapshot);
      },
      &updates);
}

class WheelControllerTest : public testing::Test {
 protected:
  WheelSnapshot Read(TabKey tab) {
    std::vector<WheelSnapshot> updates;
    auto subscription = controller_.WatchWheel(tab, Record(updates));
    EXPECT_EQ(updates.size(), 1u);
    return updates.front();
  }

  void Push(const char* execution_id,
            LaneRunStatus state,
            const char* lane = kLane,
            std::optional<std::string> control_request = std::nullopt) {
    LaneStatus status;
    status.lane = lane;
    status.execution_id = execution_id;
    status.status = state;
    status.control_request_id = control_request;
    registry_.observers().SetStatus(status);
  }

  void OpenLane() {
    registry_.GrantLane(kLane);
    for (TabKey tab : {kTab, kOtherTab}) {
      controller_.TabAvailable(tab);
      ASSERT_TRUE(registry_.Own(kLane, tab));
    }
    Push("execution", LaneRunStatus::kRunning);
  }

  struct Request {
    std::string execution;
    ExecutionControlAction action;
    std::string id;
  };
  base::test::TaskEnvironment task_environment_{
      base::test::TaskEnvironment::TimeSource::MOCK_TIME};
  bool connected_ = false;
  std::vector<Request> requests_;
  automation::LaneRegistry registry_;
  WheelController controller_{
      registry_,
      base::BindLambdaForTesting([this](std::string_view,
                                        std::string_view execution,
                                        ExecutionControlAction action,
                                        std::string_view id) {
        if (!connected_) {
          return false;
        }
        requests_.push_back({std::string(execution), action, std::string(id)});
        return true;
      }),
      base::BindRepeating([](std::string_view target) -> std::optional<TabKey> {
        return target == "exact" ? std::optional<TabKey>(kTab) : std::nullopt;
      })};
};

TEST_F(WheelControllerTest, DropAndReacquireKeepMonotonicRevisions) {
  std::vector<WheelSnapshot> updates;
  auto subscription = controller_.WatchWheel(kTab, Record(updates));
  controller_.TabAvailable(kTab);
  registry_.GrantLane(kLane);
  ASSERT_TRUE(registry_.Own(kLane, kTab));
  const auto acquired = Read(kTab);
  EXPECT_EQ(acquired.driver, WheelDriver::kMagican);
  ASSERT_TRUE(registry_.Bind(kLane, kTab));
  EXPECT_EQ(Read(kTab), acquired);

  registry_.DropTab(kTab);
  const auto cleared = Read(kTab);
  EXPECT_FALSE(cleared.driver);
  EXPECT_GT(cleared.revision, acquired.revision);
  subscription = {};
  EXPECT_EQ(Read(kTab), cleared);

  subscription = controller_.WatchWheel(kTab, Record(updates));
  ASSERT_TRUE(registry_.Own(kLane, kTab));
  const auto reacquired = Read(kTab);
  EXPECT_EQ(reacquired.driver, WheelDriver::kMagican);
  EXPECT_GT(reacquired.revision, cleared.revision);
  EXPECT_THAT(updates, ElementsAre(WheelSnapshot{}, acquired, cleared, cleared,
                                   reacquired));
}

TEST_F(WheelControllerTest, ReplacementKeepsOwnerAndIndependentTabControl) {
  registry_.GrantLane(kLane);
  controller_.TabAvailable(kTab);
  controller_.TabAvailable(kOtherTab);
  ASSERT_TRUE(registry_.Own(kLane, kTab));
  registry_.SetControl(kTab, Control::kUser);
  const auto user = Read(kTab);
  EXPECT_EQ(user.driver, WheelDriver::kYou);

  std::vector<WheelSnapshot> popup_updates;
  auto subscription = controller_.WatchWheel(kOtherTab, Record(popup_updates));
  ASSERT_EQ(registry_.ClaimPopup(kTab, kOtherTab), kLane);
  const auto popup = Read(kOtherTab);
  EXPECT_EQ(popup.driver, WheelDriver::kYou);
  EXPECT_THAT(popup_updates, ElementsAre(WheelSnapshot{}, popup));

  controller_.TabDocumentChanged(kTab);
  const auto replaced = Read(kTab);
  EXPECT_EQ(replaced.driver, WheelDriver::kYou);
  EXPECT_GT(replaced.revision, user.revision);
  EXPECT_EQ(Read(kOtherTab), popup);

  registry_.SetControl(kOtherTab, Control::kAgent);
  EXPECT_EQ(Read(kOtherTab).driver, WheelDriver::kMagican);
  Push("execution", LaneRunStatus::kPaused);
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kYou);
  EXPECT_EQ(Read(kOtherTab).driver, WheelDriver::kYou);
  Push("execution", LaneRunStatus::kRunning);
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kYou);
  EXPECT_EQ(Read(kOtherTab).driver, WheelDriver::kMagican);
  EXPECT_EQ(registry_.GetControl(kTab), Control::kUser);
}

TEST_F(WheelControllerTest,
       FencesExecutionsOnTheSameLaneAndIgnoresRetiredStatus) {
  registry_.GrantLane(kLane);
  controller_.TabAvailable(kTab);
  ASSERT_TRUE(registry_.Own(kLane, kTab));
  const auto before_status = Read(kTab);
  Push("first", LaneRunStatus::kRunning);
  const auto first = Read(kTab);
  EXPECT_EQ(first.driver, before_status.driver);
  EXPECT_GT(first.revision, before_status.revision);
  Push("first", LaneRunStatus::kRunning);
  EXPECT_EQ(Read(kTab), first);

  Push("second", LaneRunStatus::kRunning);
  const auto second = Read(kTab);
  EXPECT_EQ(second.driver, WheelDriver::kMagican);
  EXPECT_GT(second.revision, first.revision);
  Push("first", LaneRunStatus::kPaused);
  EXPECT_EQ(Read(kTab), second);

  Push("second", LaneRunStatus::kSucceeded);
  const auto terminal = Read(kTab);
  EXPECT_FALSE(terminal.driver);
  EXPECT_GT(terminal.revision, second.revision);
  Push("second", LaneRunStatus::kRunning);
  EXPECT_EQ(Read(kTab), terminal);

  Push("third", LaneRunStatus::kPaused);
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kYou);
  registry_.RevokeLane(kLane);
  const auto revoked = Read(kTab);
  EXPECT_FALSE(revoked.driver);
  Push("third", LaneRunStatus::kRunning);
  EXPECT_EQ(Read(kTab), revoked);

  registry_.GrantLane(kLane);
  const auto reopened = Read(kTab);
  EXPECT_EQ(reopened.driver, WheelDriver::kMagican);
  EXPECT_GT(reopened.revision, revoked.revision);
  Push("third", LaneRunStatus::kPaused);
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kYou);
  EXPECT_GT(Read(kTab).revision, reopened.revision);
}

TEST_F(WheelControllerTest, AgenticSessionRegrantAcceptsTheSameExecution) {
  constexpr char kExecution[] = "execution-42";
  constexpr char kSessionLane[] = "agentic-session-execution-42";
  registry_.GrantLane(kSessionLane);
  controller_.TabAvailable(kTab);
  ASSERT_TRUE(registry_.Own(kSessionLane, kTab));
  Push(kExecution, LaneRunStatus::kRunning, kSessionLane);
  EXPECT_TRUE(controller_.AgentRevision(kTab));

  registry_.EndRun(kSessionLane, /*keep_tabs=*/false);
  const auto ended = Read(kTab);
  EXPECT_FALSE(ended.driver);
  Push(kExecution, LaneRunStatus::kPaused, kSessionLane);
  EXPECT_EQ(Read(kTab), ended);

  registry_.GrantLane(kSessionLane);
  Push(kExecution, LaneRunStatus::kPaused, kSessionLane);
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kYou);
  EXPECT_GT(Read(kTab).revision, ended.revision);
}

TEST_F(WheelControllerTest, UserTakeoverHoldsOnlyThisTabAndRun) {
  registry_.GrantLane(kLane);
  controller_.TabAvailable(kTab);
  controller_.TabAvailable(kOtherTab);
  ASSERT_TRUE(registry_.Own(kLane, kTab));
  ASSERT_TRUE(registry_.Own(kLane, kOtherTab));
  ASSERT_TRUE(controller_.AgentRevision(kTab));
  const auto other = Read(kOtherTab);

  controller_.TakeWheelOnUserInput(kTab);
  EXPECT_TRUE(controller_.HasUserHold(kTab));
  EXPECT_FALSE(controller_.HasUserHold(kOtherTab));
  const auto held = Read(kTab);
  EXPECT_EQ(held.driver, WheelDriver::kYou);
  EXPECT_EQ(registry_.GetControl(kTab), Control::kAgent);
  EXPECT_EQ(Read(kOtherTab), other);
  EXPECT_FALSE(controller_.AgentRevision(kTab));

  Push("first", LaneRunStatus::kRunning);
  const auto identified = Read(kTab);
  EXPECT_EQ(identified.driver, WheelDriver::kYou);
  EXPECT_GT(identified.revision, held.revision);
  controller_.TabDocumentChanged(kTab);
  EXPECT_GT(Read(kTab).revision, identified.revision);
  EXPECT_FALSE(controller_.AgentRevision(kTab));
  EXPECT_TRUE(controller_.AgentRevision(kOtherTab));

  Push("next", LaneRunStatus::kRunning);
  EXPECT_TRUE(controller_.AgentRevision(kTab));
  registry_.RevokeLane(kLane);
  EXPECT_FALSE(controller_.AgentRevision(kTab));
}

TEST_F(WheelControllerTest, RunEndClearsRetainedTabWithoutAnyStatus) {
  registry_.GrantLane(kLane);
  controller_.TabAvailable(kTab);
  ASSERT_TRUE(registry_.Own(kLane, kTab));
  const auto acquired = Read(kTab);
  EXPECT_EQ(acquired.driver, WheelDriver::kMagican);
  const auto close = registry_.CloseLane(kLane, /*keep_tabs=*/false);
  ASSERT_THAT(close.to_close, ElementsAre(kTab));

  // The browser could not close the tab and the registry keeps it for retry.
  registry_.EndRun(kLane, /*keep_tabs=*/false);
  EXPECT_TRUE(registry_.IsOwned(kLane, kTab));
  const auto ended = Read(kTab);
  EXPECT_FALSE(ended.driver);
  EXPECT_GT(ended.revision, acquired.revision);
  registry_.EndRun(kLane, /*keep_tabs=*/false);
  EXPECT_EQ(Read(kTab), ended);

  registry_.GrantLane(kLane);
  const auto reopened = Read(kTab);
  EXPECT_EQ(reopened.driver, WheelDriver::kMagican);
  EXPECT_GT(reopened.revision, ended.revision);
}

TEST_F(WheelControllerTest, ReentryKeepsOrderAndNewWatcherSkipsQueuedPast) {
  registry_.GrantLane(kLane);
  controller_.TabAvailable(kTab);
  ASSERT_TRUE(registry_.Own(kLane, kTab));
  controller_.TabAvailable(kOtherTab);
  ASSERT_TRUE(registry_.Own(kLane, kOtherTab));
  const auto initial = Read(kTab);
  std::vector<WheelSnapshot> early;
  std::vector<WheelSnapshot> late;
  std::vector<WheelSnapshot> other;
  base::CallbackListSubscription late_subscription;
  auto trigger = controller_.WatchWheel(
      kTab, base::BindLambdaForTesting([&](WheelSnapshot snapshot) {
        if (snapshot.driver == WheelDriver::kYou && late.empty()) {
          EXPECT_EQ(Read(kOtherTab).driver, WheelDriver::kYou);
          controller_.TabDocumentChanged(kTab);
          late_subscription = controller_.WatchWheel(kTab, Record(late));
        }
      }));
  auto early_subscription = controller_.WatchWheel(kTab, Record(early));
  auto other_subscription = controller_.WatchWheel(kOtherTab, Record(other));

  Push("execution", LaneRunStatus::kPaused);
  ASSERT_EQ(early.size(), 3u);
  EXPECT_EQ(early[0], initial);
  EXPECT_EQ(early[1].driver, WheelDriver::kYou);
  EXPECT_EQ(early[2].driver, WheelDriver::kYou);
  EXPECT_GT(early[2].revision, early[1].revision);
  EXPECT_THAT(late, ElementsAre(early[2]));
  ASSERT_EQ(other.size(), 2u);
  EXPECT_EQ(other[1].driver, WheelDriver::kYou);
}

TEST_F(WheelControllerTest, ClearsOnTabAndProfileTeardown) {
  registry_.GrantLane(kLane);
  controller_.TabAvailable(kTab);
  ASSERT_TRUE(registry_.Own(kLane, kTab));
  const auto acquired = Read(kTab);
  std::vector<WheelSnapshot> updates;
  auto subscription = controller_.WatchWheel(kTab, Record(updates));

  controller_.TabClosed(kTab);
  const auto closed = Read(kTab);
  EXPECT_FALSE(closed.driver);
  EXPECT_GT(closed.revision, acquired.revision);
  EXPECT_THAT(updates, ElementsAre(acquired, closed));
  subscription = {};
  EXPECT_EQ(Read(kTab), WheelSnapshot{});

  controller_.TabAvailable(kOtherTab);
  ASSERT_TRUE(registry_.Own(kLane, kOtherTab));
  const auto other = Read(kOtherTab);
  EXPECT_EQ(other.driver, WheelDriver::kMagican);
  auto other_subscription = controller_.WatchWheel(kOtherTab, Record(updates));
  controller_.ClearTabs();
  const auto cleared = Read(kOtherTab);
  EXPECT_FALSE(cleared.driver);
  EXPECT_GT(cleared.revision, other.revision);
  EXPECT_THAT(updates, ElementsAre(acquired, closed, other, cleared));
}

TEST_F(WheelControllerTest, QueuesPauseOnceAndRequiresMatchingResume) {
  OpenLane();
  EXPECT_TRUE(controller_.TapeCaptureRevision(kTab, "execution"));
  EXPECT_FALSE(controller_.TapeCaptureRevision(kTab, "other-execution"));
  controller_.TakeWheelOnUserInput(kTab);
  controller_.TakeWheelOnUserInput(kTab);
  EXPECT_TRUE(requests_.empty());
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kYou);
  EXPECT_EQ(Read(kOtherTab).driver, WheelDriver::kMagican);

  connected_ = true;
  controller_.OnControlConnectionChanged(true);
  controller_.OnControlConnectionChanged(true);
  ASSERT_EQ(requests_.size(), 1u);
  EXPECT_EQ(requests_[0].action, ExecutionControlAction::kPause);
  EXPECT_EQ(requests_[0].execution, "execution");
  const auto pause_id = requests_[0].id;
  Push("execution", LaneRunStatus::kPaused, kLane, "wrong");
  EXPECT_EQ(Read(kOtherTab).driver, WheelDriver::kMagican);
  Push("execution", LaneRunStatus::kPaused, kLane, pause_id);
  EXPECT_EQ(Read(kOtherTab).driver, WheelDriver::kYou);

  ASSERT_TRUE(controller_.RequestResume(kTab, kLane, "execution"));
  ASSERT_EQ(requests_.size(), 2u);
  EXPECT_EQ(requests_[1].action, ExecutionControlAction::kResume);
  const auto resume_id = requests_[1].id;
  Push("execution", LaneRunStatus::kRunning);
  Push("execution", LaneRunStatus::kRunning, kLane, "wrong");
  EXPECT_FALSE(controller_.AgentRevision(kTab));
  EXPECT_FALSE(controller_.AgentRevision(kOtherTab));
  Push("execution", LaneRunStatus::kRunning, kLane, resume_id);
  EXPECT_TRUE(controller_.AgentRevision(kTab));
  EXPECT_TRUE(controller_.AgentRevision(kOtherTab));
  // A resumed lane can still show values the person entered during handoff.
  EXPECT_FALSE(controller_.TapeCaptureRevision(kTab, "execution"));
  EXPECT_FALSE(controller_.TapeCaptureRevision(kOtherTab, "execution"));
  const auto resumed = Read(kTab);
  Push("execution", LaneRunStatus::kPaused, kLane, pause_id);
  Push("execution", LaneRunStatus::kRunning, kLane, resume_id);
  EXPECT_EQ(Read(kTab), resumed);
}

class WheelControllerActiveResumeTest
    : public WheelControllerTest,
      public testing::WithParamInterface<LaneRunStatus> {};

TEST_P(WheelControllerActiveResumeTest,
       MatchingResumeReleasesAnUnacknowledgedPause) {
  OpenLane();
  connected_ = true;
  Push("execution", GetParam());
  controller_.TakeWheelOnUserInput(kTab);
  ASSERT_EQ(requests_.size(), 1u);
  EXPECT_EQ(requests_.front().action, ExecutionControlAction::kPause);
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kYou);

  ASSERT_TRUE(controller_.RequestResume(kTab, kLane, "execution"));
  ASSERT_EQ(requests_.size(), 2u);
  EXPECT_EQ(requests_.back().action, ExecutionControlAction::kResume);
  Push("execution", GetParam());
  Push("execution", GetParam(), kLane, "other-request");
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kYou);

  Push("execution", GetParam(), kLane, requests_.back().id);
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kMagican);
  EXPECT_FALSE(controller_.HasUserHold(kTab));
  task_environment_.FastForwardBy(base::Seconds(10));
  EXPECT_EQ(requests_.size(), 2u);
}

INSTANTIATE_TEST_SUITE_P(ActiveExecution,
                         WheelControllerActiveResumeTest,
                         testing::Values(LaneRunStatus::kRunning,
                                         LaneRunStatus::kWaitingChildren));

TEST_F(WheelControllerTest, RetriesAnUnacknowledgedPauseWithTheSameId) {
  OpenLane();
  connected_ = true;
  controller_.TakeWheelOnUserInput(kTab);
  ASSERT_EQ(requests_.size(), 1u);
  const auto pause_id = requests_[0].id;
  controller_.OnControlConnectionChanged(false);
  controller_.OnControlConnectionChanged(true);
  ASSERT_EQ(requests_.size(), 2u);
  EXPECT_EQ(requests_[1].id, pause_id);
  Push("execution", LaneRunStatus::kPaused, kLane, pause_id);

  controller_.OnControlConnectionChanged(false);
  controller_.OnControlConnectionChanged(true);
  EXPECT_EQ(requests_.size(), 2u);
}

TEST_F(WheelControllerTest, NavigationAndInputResendPauseForAbandonedResume) {
  OpenLane();
  connected_ = true;
  Push("execution", LaneRunStatus::kPaused);
  for (bool navigate : {true, false}) {
    const auto held_revision = Read(kTab).revision;
    EXPECT_TRUE(controller_.CanRequestResume(kTab, kLane, "execution"));
    EXPECT_FALSE(controller_.CanRequestResume(kTab, kLane, "previous-run"));
    ASSERT_TRUE(controller_.RequestResume(kTab, kLane, "execution"));
    EXPECT_EQ(Read(kTab).revision, held_revision);
    EXPECT_TRUE(Read(kTab).resume_pending);
    EXPECT_TRUE(Read(kOtherTab).resume_pending);
    EXPECT_FALSE(controller_.CanRequestResume(kOtherTab, kLane, "execution"));
    const auto resume_id = requests_.back().id;
    const size_t prior = requests_.size();
    if (navigate) {
      controller_.TabDocumentChanged(kTab);
    } else {
      controller_.TakeWheelOnUserInput(kTab);
    }
    EXPECT_FALSE(Read(kTab).resume_pending);
    EXPECT_FALSE(Read(kOtherTab).resume_pending);
    Push("execution", LaneRunStatus::kRunning, kLane, resume_id);
    task_environment_.RunUntilIdle();
    ASSERT_EQ(requests_.size(), prior + 1);
    const auto pause_id = requests_.back().id;
    EXPECT_EQ(requests_.back().action, ExecutionControlAction::kPause);
    EXPECT_NE(pause_id, resume_id);
    EXPECT_FALSE(controller_.AgentRevision(kTab));
    Push("execution", LaneRunStatus::kPaused, kLane, pause_id);
    Push("execution", LaneRunStatus::kRunning, kLane, resume_id);
    EXPECT_EQ(requests_.size(), prior + 1);
  }
}

TEST_F(WheelControllerTest, DisconnectQueuesANewPauseOnReconnect) {
  OpenLane();
  connected_ = true;
  Push("execution", LaneRunStatus::kPaused);
  ASSERT_TRUE(controller_.RequestResume(kTab, kLane, "execution"));
  const auto abandoned = requests_.back().id;
  connected_ = false;
  controller_.OnControlConnectionChanged(false);
  ASSERT_EQ(requests_.size(), 1u);

  connected_ = true;
  controller_.OnControlConnectionChanged(true);
  ASSERT_EQ(requests_.size(), 2u);
  EXPECT_EQ(requests_.back().action, ExecutionControlAction::kPause);
  EXPECT_NE(requests_.back().id, abandoned);
  const auto before_ack = requests_.back().id;
  Push("execution", LaneRunStatus::kRunning, kLane, abandoned);
  ASSERT_EQ(requests_.size(), 3u);
  EXPECT_EQ(requests_.back().action, ExecutionControlAction::kPause);
  EXPECT_NE(requests_.back().id, before_ack);
  Push("execution", LaneRunStatus::kRunning, kLane, abandoned);
  EXPECT_EQ(requests_.size(), 3u);
  EXPECT_FALSE(controller_.AgentRevision(kTab));

  Push("execution", LaneRunStatus::kPaused, kLane, requests_.back().id);
  ASSERT_TRUE(controller_.RequestResume(kTab, kLane, "execution"));
  Push("execution", LaneRunStatus::kRunning, kLane, requests_.back().id);
  EXPECT_TRUE(controller_.AgentRevision(kTab));
}

TEST_F(WheelControllerTest, ATimedOutResumeRepausesAndCanBeRetried) {
  OpenLane();
  connected_ = true;
  Push("execution", LaneRunStatus::kPaused);
  ASSERT_TRUE(controller_.RequestResume(kTab, kLane, "execution"));
  const auto expired = requests_.back().id;
  EXPECT_TRUE(Read(kTab).resume_pending);
  task_environment_.FastForwardBy(base::Seconds(10));
  EXPECT_FALSE(Read(kTab).resume_pending);
  EXPECT_FALSE(Read(kOtherTab).resume_pending);
  ASSERT_EQ(requests_.size(), 2u);
  EXPECT_EQ(requests_.back().action, ExecutionControlAction::kPause);
  EXPECT_NE(requests_.back().id, expired);

  const auto first_pause = requests_.back().id;
  Push("execution", LaneRunStatus::kRunning, kLane, expired);
  EXPECT_FALSE(controller_.AgentRevision(kTab));
  EXPECT_FALSE(controller_.AgentRevision(kOtherTab));
  ASSERT_EQ(requests_.size(), 3u);
  EXPECT_EQ(requests_.back().action, ExecutionControlAction::kPause);
  EXPECT_NE(requests_.back().id, first_pause);

  Push("execution", LaneRunStatus::kPaused, kLane, requests_.back().id);
  ASSERT_TRUE(controller_.RequestResume(kTab, kLane, "execution"));
  Push("execution", LaneRunStatus::kRunning, kLane, requests_.back().id);
  EXPECT_TRUE(controller_.AgentRevision(kTab));
  EXPECT_TRUE(controller_.AgentRevision(kOtherTab));
}

TEST_F(WheelControllerTest, RunningWithoutResumeEchoRepausesOnce) {
  OpenLane();
  connected_ = true;
  Push("execution", LaneRunStatus::kPaused);
  ASSERT_TRUE(controller_.RequestResume(kTab, kLane, "execution"));
  task_environment_.FastForwardBy(base::Seconds(10));
  ASSERT_EQ(requests_.size(), 2u);
  const auto first_pause = requests_.back().id;
  Push("execution", LaneRunStatus::kRunning);
  Push("execution", LaneRunStatus::kRunning);
  ASSERT_EQ(requests_.size(), 3u);
  EXPECT_EQ(requests_.back().action, ExecutionControlAction::kPause);
  EXPECT_NE(requests_.back().id, first_pause);
  EXPECT_FALSE(controller_.AgentRevision(kTab));
}

TEST_F(WheelControllerTest, PeerOriginDrivesAndNamesTheChip) {
  OpenLane();
  connected_ = true;
  LaneStatus peer;
  peer.lane = kLane;
  peer.execution_id = "execution";
  peer.status = LaneRunStatus::kRunning;
  peer.peer = "Asha's MacBook";
  registry_.observers().SetStatus(peer);
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kPeer);
  EXPECT_EQ(Read(kTab).peer_name, "Asha's MacBook");

  const auto first_peer_revision = Read(kTab).revision;
  peer.peer = "Bea's MacBook";
  registry_.observers().SetStatus(peer);
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kPeer);
  EXPECT_EQ(Read(kTab).peer_name, "Bea's MacBook");
  EXPECT_NE(Read(kTab).revision, first_peer_revision);

  peer.peer = "Asha's MacBook";
  // The owner's ask outranks the peer.
  peer.status = LaneRunStatus::kWaitingUser;
  peer.escalation = "loop_detected";
  registry_.observers().SetStatus(peer);
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kNeedsYou);

  // Back to the peer driving: the take-over attempt must still refuse,
  // because retiring the peer needs its admitted authority.
  peer.status = LaneRunStatus::kRunning;
  peer.escalation = std::nullopt;
  registry_.observers().SetStatus(peer);
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kPeer);
  EXPECT_EQ(Read(kTab).peer_name, "Asha's MacBook");
  controller_.TakeWheelOnUserInput(kTab);
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kPeer);
  EXPECT_EQ(Read(kTab).peer_name, "Asha's MacBook");
}

using WheelPeerDocumentTest = content::RenderViewHostTestHarness;

TEST_F(WheelPeerDocumentTest, PendingSignInPeerReleasesOnlyTheOriginalTab) {
  automation::LaneRegistry registry;
  std::string release_id;
  std::vector<ExecutionControlAction> control_requests;
  WheelController controller(
      registry,
      base::BindLambdaForTesting([&](std::string_view, std::string_view,
                                     ExecutionControlAction action,
                                     std::string_view) {
        control_requests.push_back(action);
        return true;
      }),
      base::BindRepeating([](std::string_view target) -> std::optional<TabKey> {
        return target == "exact" ? std::optional<TabKey>(kTab) : std::nullopt;
      }),
      base::BindLambdaForTesting(
          [&](std::string_view id, const automation::PeerGrant&) {
            release_id = id;
            return true;
          }));
  registry.GrantLane(kLane);
  for (TabKey tab : {kTab, kOtherTab}) {
    controller.TabAvailable(tab);
    ASSERT_TRUE(registry.Own(kLane, tab));
  }
  std::vector<WheelSnapshot> original;
  std::vector<WheelSnapshot> sibling;
  auto watch_original = controller.WatchWheel(kTab, Record(original));
  auto watch_sibling = controller.WatchWheel(kOtherTab, Record(sibling));

  LaneStatus status;
  status.lane = kLane;
  status.execution_id = "execution";
  status.status = LaneRunStatus::kWaitingUser;
  status.input_type = "browser_handoff";
  status.handoff_target_id = "exact";
  status.peer = "Paired Mac";
  const automation::PeerGrant grant{.workspace_id = "default",
                                    .tab_id = kTab,
                                    .lane = kLane,
                                    .execution_id = "execution",
                                    .generation = "original"};
  status.peer_grant = grant;
  registry.observers().SetStatus(status);
  EXPECT_EQ(original.back().driver, WheelDriver::kPeer);
  EXPECT_TRUE(original.back().peer_release_available);
  EXPECT_EQ(sibling.back().driver, WheelDriver::kMagican);
  EXPECT_FALSE(sibling.back().peer_release_available);

  ASSERT_TRUE(controller.RequestPeerTakeover(kTab, kLane, "execution",
                                             main_rfh()->GetWeakDocumentPtr()));
  ASSERT_FALSE(release_id.empty());
  EXPECT_EQ(original.back().peer_takeover_state, PeerTakeoverState::kPending);
  EXPECT_EQ(sibling.back().peer_takeover_state, PeerTakeoverState::kNone);
  EXPECT_FALSE(
      controller.OnPeerGrantReleaseAcknowledged("wrong", grant, "released"));
  auto wrong_grant = grant;
  wrong_grant.generation = "other";
  EXPECT_FALSE(controller.OnPeerGrantReleaseAcknowledged(
      release_id, wrong_grant, "released"));
  EXPECT_EQ(original.back().driver, WheelDriver::kPeer);

  EXPECT_TRUE(
      controller.OnPeerGrantReleaseAcknowledged(release_id, grant, "released"));
  EXPECT_EQ(original.back().driver, WheelDriver::kYou);
  EXPECT_TRUE(controller.HasUserHold(kTab));
  EXPECT_FALSE(controller.HasUserHold(kOtherTab));
  EXPECT_TRUE(controller.IsSignInHandoffTab(kTab));
  EXPECT_FALSE(controller.CanRequestResume(kTab, kLane, "execution"));
  EXPECT_TRUE(control_requests.empty());
  registry.observers().SetStatus(status);
  EXPECT_EQ(original.back().driver, WheelDriver::kYou);
}

TEST_F(WheelControllerTest, EscalatedPausesAndWaitsNeedTheUser) {
  OpenLane();
  connected_ = true;
  Push("execution", LaneRunStatus::kPaused);
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kYou);

  LaneStatus status;
  status.lane = kLane;
  status.execution_id = "execution";
  status.escalation = "loop_detected";
  for (auto state : {LaneRunStatus::kPaused, LaneRunStatus::kWaitingUser}) {
    status.status = state;
    registry_.observers().SetStatus(status);
    EXPECT_EQ(Read(kTab).driver, WheelDriver::kNeedsYou);
    EXPECT_EQ(Read(kOtherTab).driver, WheelDriver::kNeedsYou);
    EXPECT_FALSE(controller_.AgentRevision(kTab));
    EXPECT_FALSE(controller_.RequestResume(kTab, kLane, "execution"));
  }
}

TEST_F(WheelControllerTest, OnlyTheExactLiveHandoffTabNeedsTheUser) {
  OpenLane();
  LaneStatus handoff;
  handoff.lane = kLane;
  handoff.execution_id = "execution";
  handoff.status = LaneRunStatus::kWaitingUser;
  handoff.input_type = "browser_handoff";
  registry_.observers().SetStatus(handoff);
  EXPECT_FALSE(controller_.AgentRevision(kTab));
  EXPECT_FALSE(controller_.AgentRevision(kOtherTab));

  handoff.handoff_target_id = "unresolved";
  registry_.observers().SetStatus(handoff);
  EXPECT_FALSE(controller_.AgentRevision(kTab));
  EXPECT_FALSE(controller_.AgentRevision(kOtherTab));

  handoff.handoff_target_id = "exact";
  registry_.observers().SetStatus(handoff);
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kNeedsYou);
  EXPECT_TRUE(controller_.IsSignInHandoffTab(kTab));
  EXPECT_FALSE(controller_.IsSignInHandoffTab(kOtherTab));
  EXPECT_FALSE(controller_.AgentRevision(kTab));
  EXPECT_TRUE(controller_.AgentRevision(kOtherTab));

  controller_.TabDocumentChanged(kTab, /*replaced_contents=*/true);
  EXPECT_FALSE(controller_.IsSignInHandoffTab(kTab));
  EXPECT_EQ(Read(kTab).driver, WheelDriver::kYou);
  EXPECT_FALSE(controller_.AgentRevision(kOtherTab));
  Push("execution", LaneRunStatus::kRunning);
  EXPECT_TRUE(controller_.AgentRevision(kTab));
  EXPECT_TRUE(controller_.AgentRevision(kOtherTab));
}

TEST_F(WheelControllerTest, RecordsScopedLessonClicksWithCoalescing) {
  OpenLane();
  struct Click {
    LessonTapeScope scope;
    std::string lane;
    std::string request_id;
    bool user_input_took_wheel = false;
  };
  std::vector<Click> clicks;
  controller_.SetLessonClickCallback(base::BindRepeating(
      [](std::vector<Click>* out, const LessonTapeScope& scope,
         const std::string& lane, const std::string& request_id,
         bool user_input_took_wheel) {
        out->push_back({scope, lane, request_id, user_input_took_wheel});
      },
      &clicks));

  const base::TimeTicks start = task_environment_.NowTicks();
  controller_.NotifyLessonUserClick(kTab, start);
  EXPECT_TRUE(clicks.empty());

  controller_.SetLessonTapeScope(
      LessonTapeScope{kTab, "execution", "lesson-1", "rev-7"});
  controller_.NotifyLessonUserClick(kTab, start);
  ASSERT_EQ(1u, clicks.size());
  EXPECT_EQ("lane", clicks[0].lane);
  EXPECT_EQ("lesson-1", clicks[0].scope.lesson_id);
  EXPECT_EQ("rev-7", clicks[0].scope.tab_revision);
  EXPECT_EQ(kTab, clicks[0].scope.tab);
  EXPECT_FALSE(clicks[0].request_id.empty());

  // A sibling tab owned by the same execution is not the lesson tab.
  controller_.NotifyLessonUserClick(kOtherTab, start + base::Milliseconds(50));
  EXPECT_EQ(1u, clicks.size());

  // Repeat clicks inside the 250 ms window collapse to one frame.
  controller_.NotifyLessonUserClick(kTab, start + base::Milliseconds(100));
  EXPECT_EQ(1u, clicks.size());
  controller_.NotifyLessonUserClick(kTab, start + base::Milliseconds(300));
  ASSERT_EQ(2u, clicks.size());
  EXPECT_NE(clicks[0].request_id, clicks[1].request_id);

  // A primary-document navigation invalidates the lesson scope until the
  // shell binds the new document revision.
  controller_.TabDocumentChanged(kTab);
  controller_.NotifyLessonUserClick(kTab, start + base::Milliseconds(400));
  EXPECT_EQ(2u, clicks.size());
  controller_.SetLessonTapeScope(
      LessonTapeScope{kTab, "execution", "lesson-1", "rev-8"});
  controller_.NotifyLessonUserClick(kTab, start + base::Milliseconds(400));
  ASSERT_EQ(3u, clicks.size());

  // A new execution on the lane is not the scoped lesson.
  Push("next-execution", LaneRunStatus::kRunning);
  controller_.NotifyLessonUserClick(kTab, start + base::Milliseconds(700));
  EXPECT_EQ(3u, clicks.size());

  // Setting the new scope resets the throttle window.
  controller_.SetLessonTapeScope(
      LessonTapeScope{kTab, "next-execution", "lesson-1", "rev-8"});
  controller_.NotifyLessonUserClick(kTab, start + base::Milliseconds(700));
  EXPECT_EQ(4u, clicks.size());

  controller_.SetLessonTapeScope(std::nullopt);
  controller_.NotifyLessonUserClick(kTab, start + base::Milliseconds(1100));
  EXPECT_EQ(4u, clicks.size());
}

TEST_F(WheelControllerTest, OriginalLessonStopsIfTheBoundDocumentRetires) {
  registry_.GrantLane(kLane);
  controller_.TabAvailable(kTab);
  controller_.TabAvailable(kOtherTab);
  ASSERT_TRUE(registry_.Bind(kLane, kTab));
  Push("execution", LaneRunStatus::kRunning);
  EXPECT_EQ(std::optional<std::string>("execution"),
            controller_.ReadOriginalLessonExecution(kTab, kLane));
  EXPECT_FALSE(Read(kTab).tutor);
  EXPECT_FALSE(controller_.ReadOriginalLessonExecution(kOtherTab, kLane));
  EXPECT_FALSE(controller_.BindOriginalLessonExecution(
      LessonTapeScope{kTab, "foreign", "lesson", "rev-1"}, kLane));
  auto first = controller_.BindOriginalLessonExecution(
      LessonTapeScope{kTab, "execution", "lesson", "rev-1"}, kLane);
  ASSERT_TRUE(first);
  EXPECT_TRUE(Read(kTab).tutor);
  controller_.SetLessonTapeScope(std::nullopt);
  EXPECT_TRUE(Read(kTab).tutor);
  controller_.TabDocumentChanged(kTab);
  EXPECT_FALSE(Read(kTab).tutor);
  auto next = controller_.BindOriginalLessonExecution(
      LessonTapeScope{kTab, "execution", "lesson", "rev-2"}, kLane);
  ASSERT_TRUE(next);
  first.RunAndReset();
  EXPECT_TRUE(Read(kTab).tutor);
  ASSERT_TRUE(registry_.Own(kLane, kOtherTab));
  EXPECT_FALSE(Read(kTab).tutor);
  EXPECT_FALSE(controller_.ReadOriginalLessonExecution(kTab, kLane));
  EXPECT_FALSE(controller_.BindOriginalLessonExecution(
      LessonTapeScope{kTab, "execution", "lesson", "rev-2"}, kLane));
}

TEST_F(WheelControllerTest, OriginalLessonRejectsClickAfterDeadlineBeforeTimerRuns) {
  registry_.GrantLane(kLane);
  controller_.TabAvailable(kTab);
  ASSERT_TRUE(registry_.Bind(kLane, kTab));
  Push("execution", LaneRunStatus::kRunning);
  auto lease = controller_.BindOriginalLessonExecution(
      LessonTapeScope{kTab, "execution", "lesson", "rev-1"}, kLane);
  ASSERT_TRUE(lease);

  int clicks = 0;
  controller_.SetLessonClickCallback(base::BindLambdaForTesting(
      [&clicks](const LessonTapeScope&, const std::string&,
                const std::string&, bool) { ++clicks; }));
  // Pass an expired event time without advancing mock time, leaving the
  // OneShotTimer callback pending while exercising the click sink deadline.
  controller_.NotifyLessonUserClick(
      kTab, task_environment_.NowTicks() + base::Seconds(2));
  EXPECT_EQ(0, clicks);
  EXPECT_TRUE(Read(kTab).tutor);
}

TEST_F(WheelControllerTest, OriginalLessonStopsOnPrivateHandoff) {
  registry_.GrantLane(kLane);
  controller_.TabAvailable(kTab);
  ASSERT_TRUE(registry_.Bind(kLane, kTab));
  Push("execution", LaneRunStatus::kRunning);
  auto lease = controller_.BindOriginalLessonExecution(
      LessonTapeScope{kTab, "execution", "lesson", "rev-1"}, kLane);
  ASSERT_TRUE(lease);

  int clicks = 0;
  controller_.SetLessonClickCallback(base::BindLambdaForTesting(
      [&clicks](const LessonTapeScope&, const std::string&,
                const std::string&, bool) { ++clicks; }));
  LaneStatus private_handoff;
  private_handoff.lane = kLane;
  private_handoff.execution_id = "execution";
  private_handoff.status = LaneRunStatus::kWaitingUser;
  private_handoff.input_type = "browser_handoff";
  registry_.observers().SetStatus(private_handoff);

  EXPECT_FALSE(Read(kTab).tutor);
  controller_.NotifyLessonUserClick(kTab, task_environment_.NowTicks());
  EXPECT_EQ(0, clicks);
}

TEST_F(WheelControllerTest, OriginalLessonRecordsTheClickThatTakesWheel) {
  registry_.GrantLane(kLane);
  controller_.TabAvailable(kTab);
  ASSERT_TRUE(registry_.Bind(kLane, kTab));
  Push("execution", LaneRunStatus::kRunning);
  auto lease = controller_.BindOriginalLessonExecution(
      LessonTapeScope{kTab, "execution", "lesson", "rev-1"}, kLane);
  ASSERT_TRUE(lease);

  std::vector<bool> input_edges;
  controller_.SetLessonClickCallback(base::BindLambdaForTesting(
      [&input_edges](const LessonTapeScope&, const std::string&,
                     const std::string&, bool user_input_took_wheel) {
        input_edges.push_back(user_input_took_wheel);
      }));
  const auto now = task_environment_.NowTicks();
  const bool user_input_took_wheel =
      controller_.TakeWheelOnUserInput(kTab, /*lesson_click_follows=*/true);
  ASSERT_TRUE(user_input_took_wheel);
  controller_.NotifyLessonUserClick(kTab, now, user_input_took_wheel);

  EXPECT_THAT(input_edges, ElementsAre(true));
  EXPECT_FALSE(Read(kTab).tutor);
  controller_.NotifyLessonUserClick(kTab, now + base::Milliseconds(300));
  EXPECT_THAT(input_edges, ElementsAre(true));
}

TEST_F(WheelControllerTest, NamesOnlyTheAdmittedLessonDriverTutor) {
  OpenLane();
  EXPECT_FALSE(Read(kTab).tutor);

  controller_.SetLessonTapeScope(
      LessonTapeScope{kTab, "execution", "lesson-1", "rev-7"});
  EXPECT_TRUE(Read(kTab).tutor);
  EXPECT_FALSE(Read(kOtherTab).tutor);

  controller_.SetLessonTapeScope(std::nullopt);
  EXPECT_FALSE(Read(kTab).tutor);
}

}  // namespace
}  // namespace magican::wheel
