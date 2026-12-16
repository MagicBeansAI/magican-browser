// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <array>
#include <chrono>

#include "chrome/browser/magican/live_automation/dispatch_session.h"
#include "chrome/browser/magican/live_automation/input_gate.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::live_automation {
namespace {

using State = Coordinator::State;
using Result = InputGate::Result;
constexpr InputGate::Owner kOwner{7, 11};
constexpr uint64_t kReport = 4;
constexpr InputGate::TimePoint kNow{};
constexpr auto kDeadline = kNow + std::chrono::seconds(1);

// The fixture stands in for the browser's private binding table. The two
// controls are in the same document but have distinct node identities.
InputGate::Request Bind(DecisionRequest decision) {
  const bool edit = decision.step == Step::kEdit;
  return {.owner = kOwner,
          .request_id = decision.request_id,
          .dependency_revision = decision.revision,
          .policy_revision = 1,
          .call = {.kind = edit ? InputGate::Kind::kEdit
                                : InputGate::Kind::kActivate,
                   .target = {decision.binding_id, 13, 9, edit ? 51u : 52u,
                              decision.revision},
                   .argument = edit ? "Q4" : "report-4",
                   .expected_effect = edit ? 2u : kReport}};
}

class LiveAutomationTest : public testing::Test {
 protected:
  void SetUp() override {
    session.OnObservation(
        session.TakeRead(),
        {.revision = 1,
         .field_binding_id = 21,
         .query_generation = 1,
         .query_matches = false});
    ASSERT_TRUE(coordinator.decision());
    ASSERT_EQ(coordinator.decision()->step, Step::kEdit);
    ASSERT_TRUE(session.BeginRequest(Bind(*coordinator.decision()), kDeadline));
  }

  DispatchSession session{
      kOwner, kReport,
      DispatchSession::Grant{13, 1, "Q4", "report-4", kDeadline}};
  const Coordinator& coordinator = session.coordinator();
};

TEST_F(LiveAutomationTest, PrepareEarlyAndCommitOnlyAfterSettlement) {
  const auto edit = *coordinator.decision();
  const InputGate::Permit first{Bind(edit), 1, kDeadline};
  ASSERT_EQ(session.Dispatch(first, Bind(edit), kNow), Result::kAdmitted);

  // Results can arrive before the host sees a delivery receipt.
  constexpr std::array rows{ReportRow{kReport, 22}};
  session.OnObservation(session.TakeRead(),
                            {.revision = 2,
                             .correlated_operation_id = 1,
                             .query_generation = 2,
                             .query_matches = true,
                             .results_complete = true,
                             .rows = rows});
  ASSERT_TRUE(coordinator.prepared());
  const auto next = *coordinator.prepared();
  EXPECT_EQ(next.step, Step::kActivate);
  EXPECT_FALSE(coordinator.decision());
  EXPECT_FALSE(session.BeginRequest(Bind(next), kDeadline));
  EXPECT_EQ(session.Dispatch(first, Bind(edit), kNow), Result::kPending);

  session.OnReceipt(kOwner, 1, Delivery::kAccepted);
  ASSERT_TRUE(session.settlement());
  EXPECT_TRUE(session.settlement()->effect_verified);
  EXPECT_FALSE(coordinator.decision());
  session.OnSettlement(kOwner, {1, Delivery::kAccepted, true}, true);
  ASSERT_EQ(coordinator.decision(), next);

  const InputGate::Permit second{Bind(next), 2, kDeadline};
  ASSERT_TRUE(session.BeginRequest(second.request, kDeadline));
  ASSERT_EQ(session.Dispatch(second, Bind(next), kNow), Result::kAdmitted);
  session.OnReceipt(kOwner, 2, Delivery::kAccepted);
  session.OnObservation(session.TakeRead(),
                            {.revision = 3,
                             .destination_report_id = kReport,
                             .authorized_destination = true,
                             .heading_matches = true});
  ASSERT_TRUE(session.settlement());
  session.OnSettlement(kOwner, {2, Delivery::kAccepted, true}, true);
  EXPECT_EQ(coordinator.state(), State::kSucceeded);
  EXPECT_EQ(session.Dispatch(second, Bind(next), kNow), Result::kRejected);
}

TEST_F(LiveAutomationTest, ReplacedNodeAfterArmingCannotReceiveInput) {
  const auto edit = *coordinator.decision();
  const InputGate::Permit permit{Bind(edit), 1, kDeadline};
  auto current = permit.request;
  ++current.call.target.node_id;
  ASSERT_EQ(session.Dispatch(permit, current, kNow),
            Result::kRefusedBeforeInput);
  ASSERT_TRUE(session.settlement());
  EXPECT_FALSE(session.settlement()->effect_verified);
  EXPECT_FALSE(coordinator.decision());
  EXPECT_EQ(session.Dispatch(permit, permit.request, kNow), Result::kPending);
}

TEST_F(LiveAutomationTest, InvalidatedPermitMustSettleBeforeReplacement) {
  const auto old = *coordinator.decision();
  const InputGate::Permit late{Bind(old), 1, kDeadline};
  session.Invalidate();
  // Even an identical-looking field gets a new request after invalidation.
  session.OnObservation(session.TakeRead(),
                            {.revision = 2,
                             .field_binding_id = old.binding_id,
                             .query_generation = 1, .query_matches = false});
  ASSERT_TRUE(coordinator.decision());
  const auto fresh = *coordinator.decision();
  EXPECT_NE(fresh.request_id, old.request_id);
  EXPECT_FALSE(session.BeginRequest(Bind(fresh), kDeadline));
  EXPECT_EQ(session.Dispatch(late, Bind(fresh), kNow),
            Result::kRefusedBeforeInput);
  EXPECT_FALSE(session.BeginRequest(Bind(fresh), kDeadline));

  session.OnSettlement(kOwner, {1, Delivery::kRefusedBeforeInput, false}, true);
  const InputGate::Permit next{Bind(fresh), 2, kDeadline};
  ASSERT_TRUE(session.BeginRequest(next.request, kDeadline));
  EXPECT_EQ(session.Dispatch(late, next.request, kNow), Result::kRejected);
  EXPECT_EQ(session.Dispatch(next, next.request, kNow), Result::kAdmitted);
  session.OnReceipt(kOwner, 1, Delivery::kRefusedBeforeInput);
  EXPECT_EQ(coordinator.state(), State::kDispatching);
  session.OnReceipt(kOwner, 2, Delivery::kUnknown);
  EXPECT_EQ(coordinator.state(), State::kUnresolved);
  EXPECT_FALSE(coordinator.decision());
  EXPECT_EQ(session.Dispatch(next, next.request, kNow), Result::kPending);
}

TEST_F(LiveAutomationTest, StopDuringSelectionRetiresLatePermit) {
  const auto edit = *coordinator.decision();
  const InputGate::Permit late{Bind(edit), 1, kDeadline};
  session.Stop();
  EXPECT_EQ(session.Dispatch(late, late.request, kNow),
            Result::kRefusedBeforeInput);
  session.OnSettlement(kOwner, {1, Delivery::kRefusedBeforeInput, false}, true);
  EXPECT_EQ(coordinator.state(), State::kStopped);
  EXPECT_FALSE(coordinator.decision());
}

TEST_F(LiveAutomationTest, ChangedObservationAloneRetiresOutstandingRequest) {
  const auto old = Bind(*coordinator.decision());
  session.RequestRefresh();
  session.OnObservation(session.TakeRead(), {.revision = 2,
                                              .field_binding_id = 21,
                                              .query_generation = 1,
                                              .query_matches = false});
  ASSERT_TRUE(coordinator.decision());
  const auto fresh = Bind(*coordinator.decision());
  EXPECT_EQ(session.Dispatch({old, 1, kDeadline}, old, kNow),
            Result::kRefusedBeforeInput);
  ASSERT_TRUE(session.settlement());
  EXPECT_EQ(session.settlement()->delivery, Delivery::kRefusedBeforeInput);
  session.OnSettlement(kOwner, {1, Delivery::kRefusedBeforeInput, false},
                       false);
  session.OnSettlement(kOwner, {1, Delivery::kRefusedBeforeInput, false}, true);
  EXPECT_FALSE(session.BeginRequest(fresh, kDeadline));
  EXPECT_FALSE(coordinator.decision());
}

TEST_F(LiveAutomationTest, GapAndEarlyAckCannotArmOrReleaseOperation) {
  const auto request = Bind(*coordinator.decision());
  EXPECT_EQ(session.Dispatch({request, 2, kDeadline}, request, kNow),
            Result::kRejected);
  ASSERT_TRUE(coordinator.decision());
  const InputGate::Permit permit{request, 1, kDeadline};
  ASSERT_EQ(session.Dispatch(permit, request, kNow), Result::kAdmitted);
  session.OnSettlement(kOwner, {1, Delivery::kAccepted, true}, true);
  EXPECT_EQ(session.Dispatch(permit, request, kNow), Result::kPending);
  EXPECT_EQ(coordinator.state(), State::kDispatching);
}

TEST_F(LiveAutomationTest, CoalescesChangesAndDropsCaptureAcrossInvalidation) {
  const auto old = Bind(*coordinator.decision());
  EXPECT_EQ(session.TakeRead().sequence, 0u);
  session.RequestRefresh();
  const auto stale = session.TakeRead();
  ASSERT_NE(stale.sequence, 0u);
  session.Invalidate();
  session.Invalidate();
  EXPECT_FALSE(coordinator.decision());
  EXPECT_EQ(session.TakeRead().sequence, 0u);
  const Observation field{.revision = 2,
                          .field_binding_id = 22,
                          .query_generation = 1,
                          .query_matches = false};
  session.OnObservation(stale, field);
  EXPECT_FALSE(coordinator.decision());
  const auto current = session.TakeRead();
  ASSERT_GT(current.sequence, stale.sequence);
  session.OnObservation(stale, field);
  EXPECT_FALSE(coordinator.decision());
  session.OnObservation(current, field);
  ASSERT_TRUE(coordinator.decision());
  EXPECT_EQ(coordinator.decision()->binding_id, 22u);
  EXPECT_EQ(session.TakeRead().sequence, 0u);
  ASSERT_TRUE(session.ConfirmNeverIssued(kOwner, old.request_id));
  EXPECT_TRUE(session.BeginRequest(Bind(*coordinator.decision()), kDeadline));
}

TEST_F(LiveAutomationTest, ReceiptDuringReadSchedulesOneCausalRefresh) {
  const auto edit = Bind(*coordinator.decision());
  ASSERT_EQ(session.Dispatch({edit, 1, kDeadline}, edit, kNow),
            Result::kAdmitted);
  const auto pending = session.TakeRead();
  session.OnReceipt(kOwner, 1, Delivery::kAccepted);
  EXPECT_EQ(session.TakeRead().sequence, 0u);
  constexpr std::array rows{ReportRow{kReport, 22}};
  const Observation results{.revision = 2,
                            .query_generation = 2,
                            .query_matches = true,
                            .results_complete = true,
                            .rows = rows};
  session.OnObservation(pending, results);
  EXPECT_FALSE(session.settlement());
  const auto fresh = session.TakeRead();
  ASSERT_GT(fresh.sequence, pending.sequence);
  session.OnObservation(fresh, results);
  EXPECT_TRUE(session.settlement());
  EXPECT_EQ(session.TakeRead().sequence, 0u);
}

TEST(DispatchGrantTest, PinsInitialCallAndCapsLocalDeadline) {
  DispatchSession session{
      kOwner, kReport,
      DispatchSession::Grant{13, 1, "Q4", "report-4", kDeadline}};
  const Observation field{.revision = 1,
                          .field_binding_id = 21,
                          .query_generation = 1,
                          .query_matches = false};
  session.OnObservation(session.TakeRead(), field);
  ASSERT_TRUE(session.coordinator().decision());
  const auto request = Bind(*session.coordinator().decision());
  auto changed = request;
  changed.call.argument = "Q3";
  EXPECT_FALSE(session.BeginRequest(changed, kDeadline));
  changed = request;
  ++changed.call.expected_effect;
  EXPECT_FALSE(session.BeginRequest(changed, kDeadline));
  changed = request;
  ++changed.call.target.tab_id;
  EXPECT_FALSE(session.BeginRequest(changed, kDeadline));
  const auto later = kDeadline + std::chrono::seconds(2);
  ASSERT_TRUE(session.BeginRequest(request, later));
  EXPECT_EQ(session.Dispatch({request, 1, later}, request, kDeadline),
            Result::kRefusedBeforeInput);

  DispatchSession observer(kOwner, kReport);
  observer.OnObservation(observer.TakeRead(), field);
  EXPECT_FALSE(observer.BeginRequest(request, kDeadline));
}

TEST_F(LiveAutomationTest, StaleAcknowledgementCannotRetireDisputedRefusal) {
  const auto old = Bind(*coordinator.decision());
  session.Invalidate();
  ASSERT_EQ(session.Dispatch({old, 1, kDeadline}, old, kNow),
            Result::kRefusedBeforeInput);
  session.OnReceipt(kOwner, 1, Delivery::kAccepted);
  session.OnSettlement(kOwner, {1, Delivery::kRefusedBeforeInput, false}, true);
  ASSERT_TRUE(session.settlement());
  EXPECT_EQ(session.settlement()->delivery, Delivery::kUnknown);
  EXPECT_FALSE(coordinator.decision());
  session.OnSettlement(kOwner, {1, Delivery::kUnknown, false}, true);
  EXPECT_FALSE(session.settlement());
  EXPECT_EQ(coordinator.state(), State::kStopped);
}

}  // namespace
}  // namespace magican::live_automation
