// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/decision_preview.h"

#include "chrome/browser/magican/live_automation/preview_fixture.h"

namespace magican::live_automation {
namespace {

using DecisionPreviewTest = test::PreviewFixture;

TEST_F(DecisionPreviewTest, OldReplyCannotConsumeReplacement) {
  Observe(1);
  const auto first = preview.Select(kScope, kNow);
  ASSERT_TRUE(first);
  preview.OnChange(kScope, kNow, DecisionPreview::Change::kRelevant);
  Observe(2);
  EXPECT_FALSE(preview.Select(kScope, kNow));
  EXPECT_EQ(preview.OnReply(kScope, kScope, first->request_id, first, kNow),
            Result::kStale);
  const auto next = preview.Select(kScope, kNow);
  ASSERT_TRUE(next);
  EXPECT_EQ(preview.OnReply(kScope, kScope, first->request_id, first, kNow),
            Result::kIgnored);
  auto other = kScope;
  ++other.connection;
  EXPECT_EQ(preview.OnReply(kScope, other, next->request_id, next, kNow),
            Result::kIgnored);
  EXPECT_EQ(preview.OnReply(kScope, kScope, next->request_id, next, kNow),
            Result::kMatched);
  EXPECT_FALSE(preview.Select(kScope, kNow));
}

TEST_F(DecisionPreviewTest, ChangedTargetClosesDecisionPreview) {
  Observe(1);
  auto choice = preview.Select(kScope, kNow);
  ASSERT_TRUE(choice);
  ++choice->handle;
  EXPECT_EQ(preview.OnReply(kScope, kScope, choice->request_id, choice, kNow),
            Result::kDeclined);
  preview.OnChange(kScope, kNow, DecisionPreview::Change::kRelevant);
  EXPECT_FALSE(preview.TakeRead(kScope, kNow));
}

TEST_F(DecisionPreviewTest, RevocationDuringCaptureRetiresSession) {
  auto revoked = kScope;
  ++revoked.policy_revision;
  const auto read = preview.TakeRead(kScope, kNow);
  ASSERT_TRUE(read);
  preview.OnObservation(revoked, kNow, *read, {});
  preview.OnChange(kScope, kNow, DecisionPreview::Change::kRelevant);
  EXPECT_FALSE(preview.TakeRead(kScope, kNow));
}

TEST_F(DecisionPreviewTest, DeadlineCannotBeRenewedByReply) {
  Observe(1);
  const auto choice = preview.Select(kScope, kNow);
  ASSERT_TRUE(choice);
  EXPECT_EQ(preview.OnReply(kScope, kScope, choice->request_id, choice, kEnd),
            Result::kIgnored);
  EXPECT_FALSE(preview.Select(kScope, kNow));
}


TEST_F(DecisionPreviewTest, CoverageLossCancelsWithoutRebindingOldChoice) {
  Observe(1);
  const auto old = preview.Select(kScope, kNow);
  ASSERT_TRUE(old);
  preview.OnChange(kScope, kNow, DecisionPreview::Change::kUnrelated);
  EXPECT_FALSE(preview.TakeRead(kScope, kNow));
  EXPECT_FALSE(preview.Cancellation(kScope, kNow));
  preview.OnChange(kScope, kNow, DecisionPreview::Change::kCoverageLost);
  EXPECT_EQ(preview.Cancellation(kScope, kNow), old->request_id);
  Observe(1);
  EXPECT_FALSE(preview.Select(kScope, kNow));
  EXPECT_EQ(preview.OnReply(kScope, kScope, old->request_id, std::nullopt, kNow),
            Result::kStale);
  const auto fresh = preview.Select(kScope, kNow);
  ASSERT_TRUE(fresh);
  EXPECT_GT(fresh->request_id, old->request_id);
}

TEST_F(DecisionPreviewTest, PriorDocumentCannotConsumeCurrentRead) {
  const auto current = preview.TakeRead(kScope, kNow);
  ASSERT_TRUE(current);
  auto stale = *current;
  --stale.scope.document_epoch;
  preview.OnObservation(kScope, kNow, stale, {});
  preview.OnObservation(kScope, kNow, *current,
                        {.revision = 1,
                         .field_binding_id = 21,
                         .query_generation = 1,
                         .query_matches = false});
  ASSERT_TRUE(preview.Select(kScope, kNow));
  auto other = kScope;
  ++other.route_revision;
  preview.OnChange(other, kNow, DecisionPreview::Change::kUnrelated);
  preview.OnChange(kScope, kNow, DecisionPreview::Change::kRelevant);
  EXPECT_FALSE(preview.TakeRead(kScope, kNow));
}

TEST_F(DecisionPreviewTest, SilentHostCannotHoldSessionBeyondDeadline) {
  Observe(1);
  const auto old = preview.Select(kScope, kNow);
  ASSERT_TRUE(old);
  preview.OnTimer(kScope, kEnd);
  EXPECT_EQ(preview.OnReply(kScope, kScope, old->request_id, old, kNow),
            Result::kIgnored);
  preview.OnChange(kScope, kNow, DecisionPreview::Change::kRelevant);
  EXPECT_FALSE(preview.TakeRead(kScope, kNow));
}

TEST_F(DecisionPreviewTest, ReappearingReportDoesNotReviveHeldSelection) {
  Results(2, 22);
  const auto first = preview.Select(kScope, kNow);
  ASSERT_TRUE(first);
  preview.OnChange(kScope, kNow, DecisionPreview::Change::kRelevant);
  Results(3, 23);
  preview.OnChange(kScope, kNow, DecisionPreview::Change::kRelevant);
  Results(4, 22);
  EXPECT_EQ(preview.OnReply(kScope, kScope, first->request_id, first, kNow),
            Result::kStale);
  const auto current = preview.Select(kScope, kNow);
  ASSERT_TRUE(current);
  EXPECT_EQ(current->handle, first->handle);
  EXPECT_GT(current->request_id, first->request_id);
  EXPECT_EQ(current->revision, 4u);
}
}  // namespace
}  // namespace magican::live_automation
