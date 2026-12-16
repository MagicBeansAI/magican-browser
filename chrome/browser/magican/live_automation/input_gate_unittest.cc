// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/input_gate.h"

#include <chrono>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::live_automation {
namespace {

using Request = InputGate::Request;
using Result = InputGate::Result;

constexpr InputGate::Owner kOwner{3, 4};
constexpr InputGate::Owner kOtherEpoch{3, 5};
constexpr InputGate::TimePoint kNow{std::chrono::seconds(10)};
constexpr auto kDeadline = kNow + std::chrono::seconds(2);

class InputGateTest : public testing::Test {
 protected:
  InputGate gate_{kOwner};
  const Request request_{
      kOwner,
      7,
      8,
      9,
      {InputGate::Kind::kEdit, {10, 11, 12, 13, 14}, "query", 15}};
  const InputGate::Permit permit_{request_, 1, kDeadline};
  const Request next_{
      kOwner,
      8,
      16,
      9,
      {InputGate::Kind::kActivate, {17, 11, 12, 18, 19}, "report", 20}};
};

TEST_F(InputGateTest, SecondHandoffWaitsForDurableSettlement) {
  ASSERT_TRUE(gate_.BeginRequest(request_, kDeadline));
  EXPECT_FALSE(gate_.AcknowledgeSettlement(kOwner, 1));
  EXPECT_EQ(gate_.TryConsume(permit_, request_, kNow), Result::kAdmitted);
  gate_.Invalidate();
  EXPECT_EQ(gate_.TryConsume(permit_, next_, kDeadline), Result::kPending);
  EXPECT_FALSE(gate_.ConfirmNeverIssued(kOwner, request_.request_id));
  EXPECT_FALSE(gate_.AcknowledgeSettlement(kOtherEpoch, 1));
  EXPECT_FALSE(gate_.AcknowledgeSettlement(kOwner, 2));
  EXPECT_FALSE(gate_.BeginRequest(next_, kDeadline));

  ASSERT_TRUE(gate_.AcknowledgeSettlement(kOwner, 1));
  EXPECT_FALSE(gate_.AcknowledgeSettlement(kOwner, 1));
  EXPECT_FALSE(gate_.BeginRequest(request_, kDeadline));
  Request retargeted = next_;
  ++retargeted.call.target.tab_id;
  EXPECT_FALSE(gate_.BeginRequest(retargeted, kDeadline));
  ASSERT_TRUE(gate_.BeginRequest(next_, kDeadline));
  EXPECT_EQ(gate_.TryConsume(permit_, request_, kNow), Result::kRejected);
  EXPECT_EQ(gate_.TryConsume({next_, 1, kDeadline}, next_, kNow),
            Result::kRejected);
  EXPECT_EQ(gate_.TryConsume({next_, 2, kDeadline}, next_, kNow),
            Result::kAdmitted);
}

TEST_F(InputGateTest, IncompleteOrUnrelatedRequestsCannotClaimOwnership) {
  Request incomplete = request_;
  incomplete.call.target.node_id = 0;
  EXPECT_FALSE(gate_.BeginRequest(incomplete, kDeadline));
  incomplete = request_;
  incomplete.call.kind = InputGate::Kind::kUnknown;
  EXPECT_FALSE(gate_.BeginRequest(incomplete, kDeadline));
  incomplete = request_;
  incomplete.owner = kOtherEpoch;
  EXPECT_FALSE(gate_.BeginRequest(incomplete, kDeadline));
  ASSERT_TRUE(gate_.BeginRequest(request_, kDeadline));
  EXPECT_EQ(gate_.TryConsume({incomplete, 1, kDeadline}, request_, kNow),
            Result::kRejected);
  EXPECT_EQ(gate_.TryConsume({request_, 0, kDeadline}, request_, kNow),
            Result::kRejected);
  EXPECT_EQ(gate_.TryConsume({request_, 2, kDeadline}, request_, kNow),
            Result::kRejected);
  EXPECT_EQ(gate_.TryConsume(permit_, request_, kNow), Result::kAdmitted);
}

TEST_F(InputGateTest, MatchingPermitAndCurrentCallCannotReplaceOriginalCall) {
  Request mutable_request = request_;
  ASSERT_TRUE(gate_.BeginRequest(mutable_request, kDeadline));
  mutable_request.call.argument = "different query";
  EXPECT_EQ(
      gate_.TryConsume({mutable_request, 1, kDeadline}, mutable_request, kNow),
      Result::kRefusedBeforeInput);
}

TEST_F(InputGateTest, ChangedPermitOrCurrentFactsConsumeAsUnused) {
  auto check = [this](void (*change)(Request&)) {
    Request changed = request_;
    change(changed);
    for (bool change_permit : {true, false}) {
      InputGate gate(kOwner);
      ASSERT_TRUE(gate.BeginRequest(request_, kDeadline));
      const InputGate::Permit permit{change_permit ? changed : request_, 1,
                                     kDeadline};
      EXPECT_EQ(
          gate.TryConsume(permit, change_permit ? request_ : changed, kNow),
          Result::kRefusedBeforeInput);
      EXPECT_EQ(gate.TryConsume(permit_, request_, kNow), Result::kPending);
      EXPECT_FALSE(gate.BeginRequest(next_, kDeadline));
      EXPECT_TRUE(gate.AcknowledgeSettlement(kOwner, 1));
    }
  };
  check([](Request& r) { ++r.dependency_revision; });
  check([](Request& r) { ++r.policy_revision; });
  check([](Request& r) { r.call.kind = InputGate::Kind::kActivate; });
  check([](Request& r) { ++r.call.target.handle; });
  check([](Request& r) { ++r.call.target.tab_id; });
  check([](Request& r) { ++r.call.target.document_epoch; });
  check([](Request& r) { ++r.call.target.node_id; });
  check([](Request& r) { ++r.call.target.facts_revision; });
  check([](Request& r) { r.call.argument += " "; });
  check([](Request& r) { ++r.call.expected_effect; });
}

TEST_F(InputGateTest, PermitCanShortenButNeverRenewOriginalDeadline) {
  const auto later = kDeadline + std::chrono::seconds(1);
  ASSERT_TRUE(gate_.BeginRequest(request_, kDeadline));
  EXPECT_FALSE(gate_.BeginRequest(request_, later));
  EXPECT_EQ(gate_.TryConsume({request_, 1, later}, request_, kDeadline),
            Result::kRefusedBeforeInput);
  ASSERT_TRUE(gate_.AcknowledgeSettlement(kOwner, 1));
  ASSERT_TRUE(gate_.BeginRequest(next_, later));
  EXPECT_EQ(gate_.TryConsume({next_, 2, kDeadline}, next_, kDeadline),
            Result::kRefusedBeforeInput);
}

TEST_F(InputGateTest, CancellationWithoutIssuanceLeavesNoOperationGap) {
  ASSERT_TRUE(gate_.BeginRequest(request_, kDeadline));
  gate_.Invalidate();
  EXPECT_FALSE(gate_.ConfirmNeverIssued(kOtherEpoch, request_.request_id));
  EXPECT_FALSE(gate_.BeginRequest(next_, kDeadline));
  ASSERT_TRUE(gate_.ConfirmNeverIssued(kOwner, request_.request_id));
  ASSERT_TRUE(gate_.BeginRequest(next_, kDeadline));
  EXPECT_FALSE(gate_.ConfirmNeverIssued(kOwner, request_.request_id));
  EXPECT_EQ(gate_.TryConsume(permit_, request_, kNow), Result::kRejected);
  EXPECT_EQ(gate_.TryConsume({next_, 1, kDeadline}, next_, kNow),
            Result::kAdmitted);
}

TEST_F(InputGateTest, InvalidationPersistsEvenWhenOriginalFactsReturn) {
  ASSERT_TRUE(gate_.BeginRequest(request_, kDeadline));
  gate_.Invalidate();
  EXPECT_EQ(gate_.TryConsume(permit_, request_, kNow),
            Result::kRefusedBeforeInput);
  EXPECT_FALSE(gate_.ConfirmNeverIssued(kOwner, request_.request_id));
  EXPECT_FALSE(gate_.BeginRequest(next_, kDeadline));
  ASSERT_TRUE(gate_.AcknowledgeSettlement(kOwner, 1));
  ASSERT_TRUE(gate_.BeginRequest(next_, kDeadline));
  EXPECT_EQ(gate_.TryConsume({next_, 2, kDeadline}, next_, kNow),
            Result::kAdmitted);
}

TEST_F(InputGateTest, StopBeforeHandoffRefusesLateIssuancePermanently) {
  ASSERT_TRUE(gate_.BeginRequest(request_, kDeadline));
  gate_.Stop();
  EXPECT_EQ(gate_.TryConsume(permit_, request_, kNow),
            Result::kRefusedBeforeInput);
  ASSERT_TRUE(gate_.AcknowledgeSettlement(kOwner, 1));
  EXPECT_FALSE(gate_.BeginRequest(next_, kDeadline));
}

TEST_F(InputGateTest, StopAfterHandoffCannotProveNonDelivery) {
  ASSERT_TRUE(gate_.BeginRequest(request_, kDeadline));
  EXPECT_EQ(gate_.TryConsume(permit_, request_, kNow), Result::kAdmitted);
  gate_.Stop();
  EXPECT_EQ(gate_.TryConsume(permit_, request_, kNow), Result::kPending);
  ASSERT_TRUE(gate_.AcknowledgeSettlement(kOwner, 1));
  EXPECT_EQ(gate_.TryConsume(permit_, request_, kNow), Result::kRejected);
  EXPECT_FALSE(gate_.BeginRequest(next_, kDeadline));
}

TEST_F(InputGateTest, ObservedTakeoverRetiresTheEpoch) {
  ASSERT_TRUE(gate_.BeginRequest(request_, kDeadline));
  Request current = request_;
  current.owner = kOtherEpoch;
  EXPECT_EQ(gate_.TryConsume(permit_, current, kNow),
            Result::kRefusedBeforeInput);
  ASSERT_TRUE(gate_.AcknowledgeSettlement(kOwner, 1));
  EXPECT_FALSE(gate_.BeginRequest(next_, kDeadline));
}

TEST_F(InputGateTest, DuplicateReplyCannotHideLocalTakeover) {
  ASSERT_TRUE(gate_.BeginRequest(request_, kDeadline));
  ASSERT_EQ(gate_.TryConsume(permit_, request_, kNow), Result::kAdmitted);
  auto current = request_;
  current.owner = kOtherEpoch;
  EXPECT_EQ(gate_.TryConsume(permit_, current, kNow), Result::kPending);
  ASSERT_TRUE(gate_.AcknowledgeSettlement(kOwner, 1));
  EXPECT_FALSE(gate_.BeginRequest(next_, kDeadline));
}

}  // namespace
}  // namespace magican::live_automation
