// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/recording_test_gate.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::helpers {
namespace {

TEST(RecordingTestGateTest, CancelDoesNotSettleUntilTheMatchingEvent) {
  RecordingTestAttempt attempt;
  attempt.Begin("test-a");
  EXPECT_TRUE(attempt.NoteCancel());
  EXPECT_TRUE(attempt.open());
  EXPECT_EQ(attempt.id(), "test-a");

  const std::string older = "test-old";
  EXPECT_EQ(attempt.Observe("voice.recording.ready", &older),
            RecordingTestEvent::kUnrelated);
  EXPECT_EQ(attempt.Observe("voice.error", nullptr),
            RecordingTestEvent::kUnrelated);
  EXPECT_TRUE(attempt.open());
  EXPECT_EQ(attempt.id(), "test-a");

  EXPECT_EQ(attempt.Observe("voice.error", &attempt.id()),
            RecordingTestEvent::kCancelled);
  attempt.Settle();
  EXPECT_FALSE(attempt.open());

  const std::string stale = "test-a";
  EXPECT_EQ(attempt.Observe("voice.recording.ready", &stale),
            RecordingTestEvent::kUnrelated);
  EXPECT_EQ(attempt.Observe("voice.error", nullptr),
            RecordingTestEvent::kUnrelated);
}

TEST(RecordingTestGateTest, AReadyEventForAnotherIdDoesNotFinishThisTest) {
  RecordingTestAttempt attempt;
  attempt.Begin("test-b");
  const std::string other = "test-a";
  EXPECT_EQ(attempt.Observe("voice.recording.ready", &other),
            RecordingTestEvent::kUnrelated);
  EXPECT_EQ(attempt.Observe("voice.error", &other),
            RecordingTestEvent::kUnrelated);
  EXPECT_TRUE(attempt.open());

  EXPECT_EQ(attempt.Observe("voice.recording.ready", &attempt.id()),
            RecordingTestEvent::kReady);
  EXPECT_EQ(attempt.Observe("voice.error", &attempt.id()),
            RecordingTestEvent::kFailed);
  attempt.Settle();
  EXPECT_FALSE(attempt.NoteCancel());
}

TEST(RecordingTestGateTest, ASecondCancelAsksToRetireTheRuntime) {
  RecordingTestAttempt attempt;
  attempt.Begin("test-c");
  EXPECT_TRUE(attempt.NoteCancel());
  EXPECT_FALSE(attempt.NoteCancel());
  EXPECT_TRUE(attempt.open());
  EXPECT_TRUE(attempt.cancel_queued());
  attempt.Settle();
  EXPECT_FALSE(attempt.open());
  EXPECT_FALSE(attempt.cancel_queued());
}

}  // namespace
}  // namespace magican::helpers
