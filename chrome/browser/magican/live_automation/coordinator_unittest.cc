// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/coordinator.h"

#include <array>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::live_automation {
namespace {

using State = Coordinator::State;
constexpr uint64_t kAttempt = 7;
constexpr uint64_t kReport = 4;
constexpr std::array kRows{ReportRow{3, 30}, ReportRow{kReport, 40}};

Observation Results(uint64_t revision = 2) {
  return {.revision = revision,
          .correlated_operation_id = 1,
          .query_generation = 2,
          .query_matches = true,
          .results_complete = true,
          .rows = kRows};
}

class CoordinatorTest : public testing::Test {
 protected:
  void Observe(const Observation& view) {
    coordinator.OnObservation(coordinator.BeginRead(), view);
  }

  void SetUp() override {
    Observe({.revision = 1,
             .field_binding_id = 11,
             .query_generation = 1,
             .query_matches = false});
    ASSERT_TRUE(coordinator.decision());
    ASSERT_TRUE(coordinator.BeginDispatch(*coordinator.decision(), 1));
  }

  Coordinator coordinator{kAttempt, kReport};
};

TEST_F(CoordinatorTest, ReusesUniqueBindingOnlyAfterReceiptAndDurableAck) {
  Observe(Results());
  ASSERT_TRUE(coordinator.prepared());
  const auto staged = *coordinator.prepared();
  EXPECT_EQ(staged.binding_id, 40u);
  EXPECT_EQ(staged.step, Step::kActivate);
  Observe(
      Results());  // Unrelated activity leaves the same dependency revision.
  EXPECT_EQ(coordinator.prepared(), staged);
  EXPECT_FALSE(coordinator.decision());
  EXPECT_FALSE(coordinator.BeginDispatch(staged, 2));
  coordinator.OnSettlement(kAttempt, {1, Delivery::kAccepted, true}, true);
  EXPECT_FALSE(coordinator.settlement());

  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  ASSERT_TRUE(coordinator.settlement());
  EXPECT_TRUE(coordinator.settlement()->effect_verified);
  EXPECT_FALSE(coordinator.BeginDispatch(staged, 2));
  coordinator.OnSettlement(kAttempt + 1, {1, Delivery::kAccepted, true}, true);
  coordinator.OnSettlement(kAttempt, {2, Delivery::kAccepted, true}, true);
  EXPECT_FALSE(coordinator.decision());
  coordinator.OnSettlement(kAttempt, {1, Delivery::kAccepted, true}, true);
  EXPECT_EQ(coordinator.decision(), staged);
  ASSERT_TRUE(coordinator.BeginDispatch(staged, 2));
  coordinator.OnSettlement(kAttempt, {1, Delivery::kAccepted, true}, true);
  EXPECT_FALSE(coordinator.BeginDispatch(staged, 2));
}

TEST_F(CoordinatorTest, ReplacementRetiresEarlyBindingAndLateReply) {
  Observe(Results());
  ASSERT_TRUE(coordinator.prepared());
  const auto old = *coordinator.prepared();
  const auto pending = coordinator.BeginRead();
  coordinator.Invalidate();
  coordinator.OnObservation(pending, Results(3));
  EXPECT_FALSE(coordinator.prepared());

  constexpr std::array replacement{ReportRow{kReport, 41}};
  auto view = Results(4);
  view.rows = replacement;
  Observe(view);
  ASSERT_TRUE(coordinator.prepared());
  EXPECT_EQ(coordinator.prepared()->binding_id, 41u);
  EXPECT_FALSE(coordinator.settlement());
  EXPECT_FALSE(coordinator.decision());
  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  coordinator.OnSettlement(kAttempt, {1, Delivery::kAccepted, true}, true);
  ASSERT_TRUE(coordinator.decision());
  const auto replaced = *coordinator.decision();
  EXPECT_EQ(replaced.binding_id, 41u);
  Observe(Results(5));  // The original binding reappears during selection.
  ASSERT_TRUE(coordinator.decision());
  const auto latest = *coordinator.decision();
  EXPECT_NE(latest.request_id, old.request_id);
  EXPECT_FALSE(coordinator.BeginDispatch(old, 2));
  EXPECT_FALSE(coordinator.BeginDispatch(replaced, 2));
  EXPECT_EQ(coordinator.decision(), latest);
  EXPECT_TRUE(coordinator.BeginDispatch(latest, 2));
}

TEST_F(CoordinatorTest, SettlementSurvivesInvalidationOfTheNextStep) {
  Observe(Results());
  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  coordinator.Invalidate();
  ASSERT_TRUE(coordinator.settlement());
  EXPECT_TRUE(coordinator.settlement()->effect_verified);
  coordinator.OnSettlement(kAttempt, {1, Delivery::kAccepted, true}, true);
  EXPECT_FALSE(coordinator.decision());
  EXPECT_FALSE(coordinator.settlement());
  Observe({.revision = 3,
           .field_binding_id = 11,
           .query_generation = 1,
           .query_matches = false});
  EXPECT_FALSE(coordinator.decision());  // No second edit on the old baseline.
  Observe(Results(4));
  ASSERT_TRUE(coordinator.decision());
  EXPECT_EQ(coordinator.decision()->step, Step::kActivate);
}

TEST_F(CoordinatorTest, WrongOperationCannotRetireTheCurrentDecision) {
  Observe(Results());
  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  coordinator.OnSettlement(kAttempt, {1, Delivery::kAccepted, true}, true);
  const auto current = coordinator.decision();
  ASSERT_TRUE(current);
  auto unrelated = Results(10);
  unrelated.correlated_operation_id = 99;
  Observe(unrelated);
  EXPECT_EQ(coordinator.decision(), current);
  EXPECT_FALSE(coordinator.BeginDispatch(*current, 1));
  EXPECT_EQ(coordinator.decision(), current);
  Observe(Results(3));
  ASSERT_TRUE(coordinator.decision());
  EXPECT_EQ(coordinator.decision()->revision, 3u);
}

TEST_F(CoordinatorTest, UncertainOrderingRequiresReadStartedAfterAcceptance) {
  auto view = Results();
  view.correlated_operation_id = 0;
  Observe(view);
  ASSERT_TRUE(coordinator.prepared());
  const auto pending = coordinator.BeginRead();
  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  coordinator.OnObservation(pending, view);
  EXPECT_FALSE(coordinator.prepared());
  EXPECT_FALSE(coordinator.settlement());
  Observe(view);
  ASSERT_TRUE(coordinator.settlement());
  EXPECT_TRUE(coordinator.settlement()->effect_verified);
}

TEST_F(CoordinatorTest, ReceiptFirstRequiresCompleteCurrentUniqueResult) {
  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  EXPECT_EQ(coordinator.state(), State::kVerifying);
  auto view = Results();
  view.query_generation = 1;
  Observe(view);
  EXPECT_FALSE(coordinator.prepared());
  view = Results(3);
  view.query_matches = false;
  Observe(view);
  view = Results(4);
  view.results_complete = false;
  Observe(view);
  constexpr std::array duplicates{ReportRow{kReport, 20},
                                  ReportRow{kReport, 21}};
  view = Results(5);
  view.rows = duplicates;
  Observe(view);
  EXPECT_FALSE(coordinator.prepared());
  EXPECT_FALSE(coordinator.settlement());
  Observe(Results(6));
  EXPECT_EQ(coordinator.state(), State::kSettling);
}

TEST_F(CoordinatorTest,
       ActivationNeedsAuthorizedDestinationIdentityAndHeading) {
  Observe(Results());
  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  coordinator.OnSettlement(kAttempt, {1, Delivery::kAccepted, true}, true);
  ASSERT_TRUE(coordinator.decision());
  ASSERT_TRUE(coordinator.BeginDispatch(*coordinator.decision(), 2));
  Observation destination{.revision = 3,
                          .correlated_operation_id = 2,
                          .destination_report_id = kReport,
                          .heading_matches = true};
  Observe(destination);
  coordinator.OnReceipt(kAttempt, 2, Delivery::kAccepted);
  EXPECT_FALSE(coordinator.settlement());
  destination.revision++;
  destination.authorized_destination = true;
  destination.destination_report_id++;
  Observe(destination);
  EXPECT_FALSE(coordinator.settlement());
  destination.revision++;
  destination.destination_report_id = kReport;
  destination.heading_matches = false;
  Observe(destination);
  EXPECT_FALSE(coordinator.settlement());
  destination.revision++;
  destination.heading_matches = true;
  Observe(destination);
  EXPECT_EQ(coordinator.state(), State::kSettling);
  coordinator.OnSettlement(kAttempt, {2, Delivery::kAccepted, true}, true);
  EXPECT_EQ(coordinator.state(), State::kSucceeded);
}

TEST_F(CoordinatorTest, StopAfterDispatchReconcilesWithoutReopening) {
  Observe(Results());
  coordinator.Stop();
  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  ASSERT_TRUE(coordinator.settlement());
  EXPECT_FALSE(coordinator.settlement()->effect_verified);
  coordinator.OnSettlement(kAttempt, {1, Delivery::kUnknown, false}, true);
  Observe(Results(3));
  EXPECT_EQ(coordinator.receipt(), Delivery::kAccepted);
  EXPECT_EQ(coordinator.state(), State::kUnresolved);
  EXPECT_FALSE(coordinator.prepared());
  EXPECT_FALSE(coordinator.settlement());
}

TEST_F(CoordinatorTest, WrongAndDuplicateReceiptsCannotAdvanceOrOverwrite) {
  Observe(Results());
  coordinator.OnReceipt(kAttempt + 1, 1, Delivery::kAccepted);
  coordinator.OnReceipt(kAttempt, 2, Delivery::kAccepted);
  EXPECT_FALSE(coordinator.receipt());
  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  EXPECT_EQ(coordinator.state(), State::kSettling);
  coordinator.OnSettlement(kAttempt, {1, Delivery::kAccepted, true}, true);
  ASSERT_TRUE(coordinator.decision());
  coordinator.OnReceipt(kAttempt, 1, Delivery::kRefusedBeforeInput);
  EXPECT_EQ(coordinator.receipt(), Delivery::kAccepted);
  EXPECT_EQ(coordinator.state(), State::kUnresolved);
  EXPECT_FALSE(coordinator.decision());
}

TEST_F(CoordinatorTest, ConflictingReceiptWithdrawsUnsettledSuccess) {
  Observe(Results());
  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  ASSERT_TRUE(coordinator.settlement());
  ASSERT_TRUE(coordinator.settlement()->effect_verified);
  coordinator.OnReceipt(kAttempt, 1, Delivery::kUnknown);
  coordinator.OnSettlement(kAttempt, {1, Delivery::kAccepted, true}, true);
  EXPECT_EQ(coordinator.state(), State::kUnresolved);
  ASSERT_TRUE(coordinator.settlement());
  EXPECT_EQ(coordinator.settlement()->delivery, Delivery::kUnknown);
  EXPECT_FALSE(coordinator.settlement()->effect_verified);
  EXPECT_FALSE(coordinator.prepared());
}

TEST_F(CoordinatorTest, UnknownDeliveryOverridesApparentlyCorrectPage) {
  Observe(Results());
  coordinator.OnReceipt(kAttempt, 1, Delivery::kUnknown);
  EXPECT_EQ(coordinator.state(), State::kUnresolved);
  EXPECT_FALSE(coordinator.prepared());
  ASSERT_TRUE(coordinator.settlement());
  EXPECT_FALSE(coordinator.settlement()->effect_verified);
}

TEST_F(CoordinatorTest, RefusalWaitsForSettlementAndDoesNotRetry) {
  coordinator.OnReceipt(kAttempt, 1, Delivery::kRefusedBeforeInput);
  Observe(Results());
  EXPECT_EQ(coordinator.state(), State::kSettling);
  EXPECT_FALSE(coordinator.prepared());
  coordinator.OnSettlement(kAttempt, {1, Delivery::kRefusedBeforeInput, false},
                           true);
  EXPECT_EQ(coordinator.state(), State::kStopped);
}

TEST_F(CoordinatorTest, FailedPersistenceCannotResumeWithLateAck) {
  Observe(Results());
  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  coordinator.OnSettlement(kAttempt, {1, Delivery::kAccepted, true}, false);
  coordinator.OnSettlement(kAttempt, {1, Delivery::kAccepted, true}, true);
  EXPECT_EQ(coordinator.state(), State::kUnresolved);
  EXPECT_FALSE(coordinator.prepared());
}

TEST_F(CoordinatorTest, MissingReceiptTimesOutWithoutReplay) {
  Observe(Results());
  coordinator.OnTimeout();
  EXPECT_EQ(coordinator.state(), State::kUnresolved);
  ASSERT_TRUE(coordinator.settlement());
  EXPECT_EQ(coordinator.settlement()->delivery, Delivery::kUnknown);
  EXPECT_FALSE(coordinator.decision());
}

TEST(CoordinatorBaselineTest, FreshDestinationNeedsNoInput) {
  Coordinator coordinator(kAttempt, kReport);
  coordinator.OnObservation(coordinator.BeginRead(),
                            {.revision = 1,
                             .destination_report_id = kReport,
                             .authorized_destination = true,
                             .heading_matches = true});
  EXPECT_EQ(coordinator.state(), State::kAlreadySatisfied);
  EXPECT_FALSE(coordinator.decision());
  EXPECT_FALSE(coordinator.settlement());
}

TEST(CoordinatorBaselineTest, MissingQueryEvidenceCannotRequestEdit) {
  Coordinator coordinator(kAttempt, kReport);
  coordinator.OnObservation(coordinator.BeginRead(),
                            {.revision = 1,
                             .field_binding_id = 11,
                             .query_generation = 1});
  EXPECT_FALSE(coordinator.decision());
}

TEST_F(CoordinatorTest, SharedControlCannotIdentifyReport) {
  constexpr std::array rows{ReportRow{kReport, 40}, ReportRow{3, 40}};
  auto view = Results();
  view.rows = rows;
  Observe(view);
  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  EXPECT_FALSE(coordinator.prepared());
  EXPECT_FALSE(coordinator.settlement());
}

TEST_F(CoordinatorTest, SameRevisionCanSupplyMissingOrderingProof) {
  auto early = Results();
  early.correlated_operation_id = 0;
  Observe(early);
  const auto staged = coordinator.prepared();
  ASSERT_TRUE(staged);
  Observe(Results());
  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  ASSERT_TRUE(coordinator.settlement());
  coordinator.OnSettlement(kAttempt, {1, Delivery::kAccepted, true}, true);
  EXPECT_EQ(coordinator.decision(), staged);
}

TEST_F(CoordinatorTest, IncompleteProofCannotPromoteSameRevision) {
  auto early = Results();
  early.correlated_operation_id = 0;
  Observe(early);
  ASSERT_TRUE(coordinator.prepared());
  auto incomplete = Results();
  incomplete.results_complete = false;
  Observe(incomplete);
  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  EXPECT_FALSE(coordinator.prepared());
  EXPECT_FALSE(coordinator.settlement());
}

TEST_F(CoordinatorTest, ContradictionAfterTerminalAckCannotReopenAttempt) {
  coordinator.OnReceipt(kAttempt, 1, Delivery::kRefusedBeforeInput);
  coordinator.OnSettlement(kAttempt, {1, Delivery::kRefusedBeforeInput, false},
                           true);
  ASSERT_EQ(coordinator.state(), State::kStopped);
  coordinator.OnReceipt(kAttempt, 1, Delivery::kAccepted);
  EXPECT_EQ(coordinator.state(), State::kStopped);
  EXPECT_FALSE(coordinator.settlement());
}

}  // namespace
}  // namespace magican::live_automation
