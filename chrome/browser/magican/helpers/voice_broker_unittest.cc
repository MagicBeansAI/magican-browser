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

}  // namespace
}  // namespace magican::helpers
