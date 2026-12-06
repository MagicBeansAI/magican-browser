// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/voice_broker.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::helpers {
namespace {

TEST(VoicePlaybackEndTest, InterruptedRealtimeOutputClearsPlayback) {
  EXPECT_TRUE(ShouldClearVoicePlayback("audio.output.ended", true));
  EXPECT_FALSE(ShouldClearVoicePlayback("audio.output.ended", false));
  EXPECT_FALSE(ShouldClearVoicePlayback("audio.output.ended", std::nullopt));
}

TEST(VoicePlaybackEndTest, ResponseInterruptionDefaultsToClear) {
  EXPECT_TRUE(ShouldClearVoicePlayback("response.interrupted", std::nullopt));
  EXPECT_FALSE(ShouldClearVoicePlayback("response.interrupted", false));
  EXPECT_FALSE(ShouldClearVoicePlayback("speech.started", true));
}

TEST(VoiceSessionEndTest, RecoverablePttErrorLeavesTheSessionUp) {
  EXPECT_FALSE(VoiceEventEndsSession("session.error", true));
  EXPECT_FALSE(VoiceEventEndsSession("error", true));
  EXPECT_TRUE(VoiceEventEndsSession("session.error", false));
  EXPECT_TRUE(VoiceEventEndsSession("error", false));
  EXPECT_TRUE(VoiceEventEndsSession("session.error", std::nullopt));
  EXPECT_TRUE(VoiceEventEndsSession("error", std::nullopt));
  EXPECT_TRUE(VoiceEventEndsSession("session.ended", true));
  EXPECT_FALSE(VoiceEventEndsSession("transcript.user", false));
}

TEST(VoiceIdleTimerTest, ContinuousReadyExpiresAfterConfiguredQuiet) {
  const auto start = base::TimeTicks() + base::Seconds(1);
  VoiceIdleTimer idle(VoiceStart::kWake, base::Seconds(8));
  EXPECT_FALSE(idle.Expired(start + base::Minutes(1)));
  idle.Ready(start);
  EXPECT_FALSE(idle.Expired(start + base::Seconds(8) - base::Milliseconds(1)));
  EXPECT_TRUE(idle.Expired(start + base::Seconds(8)));
}

TEST(VoiceIdleTimerTest, SpeechAndOutputMustBothFinishBeforeQuietStarts) {
  const auto start = base::TimeTicks() + base::Seconds(1);
  VoiceIdleTimer idle(VoiceStart::kWake, base::Seconds(12));
  idle.Ready(start);
  idle.SetSpeechActive(true, start + base::Seconds(2));
  EXPECT_FALSE(idle.Expired(start + base::Seconds(20)));
  idle.SetOutputActive(true, start + base::Seconds(20));
  idle.SetSpeechActive(false, start + base::Seconds(22));
  EXPECT_FALSE(idle.Expired(start + base::Seconds(50)));
  idle.SetOutputActive(false, start + base::Seconds(52));
  idle.SetOutputActive(false, start + base::Seconds(58));
  EXPECT_FALSE(idle.Expired(start + base::Seconds(63)));
  EXPECT_TRUE(idle.Expired(start + base::Seconds(64)));
}

TEST(VoiceIdleTimerTest, HoldReleaseExpiresAndReengageInvalidatesOldDeadline) {
  const auto start = base::TimeTicks() + base::Seconds(1);
  VoiceIdleTimer idle(VoiceStart::kHold, base::Seconds(8));
  idle.Ready(start);
  EXPECT_FALSE(idle.Expired(start + base::Minutes(2)));
  idle.HoldReleased(start + base::Minutes(2));
  EXPECT_FALSE(idle.Expired(start + base::Seconds(239)));
  EXPECT_TRUE(idle.Expired(start + base::Minutes(4)));
  idle.HoldEngaged();
  EXPECT_FALSE(idle.Expired(start + base::Minutes(6)));
  idle.HoldReleased(start + base::Minutes(6));
  EXPECT_TRUE(idle.Expired(start + base::Minutes(8)));
}

TEST(VoiceIdleTimerTest, RecordedNotesHaveNoStreamingIdleDeadline) {
  const auto start = base::TimeTicks() + base::Seconds(1);
  VoiceIdleTimer idle(VoiceStart::kNote, base::Seconds(8));
  idle.Ready(start);
  idle.HoldReleased(start);
  EXPECT_FALSE(idle.Expired(start + base::Minutes(3)));
}

}  // namespace
}  // namespace magican::helpers
