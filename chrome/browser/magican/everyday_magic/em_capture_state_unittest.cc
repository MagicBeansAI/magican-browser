// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_capture_state.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::em {
namespace {

TEST(EmCaptureStateTest, NotListeningIsStopped) {
  EXPECT_EQ(DeriveTabCaptureState(false, false, true), TabCaptureState::kStopped);
  EXPECT_EQ(DeriveTabCaptureState(false, false, false), TabCaptureState::kStopped);
}

TEST(EmCaptureStateTest, ListeningSplitsOnTheActiveTab) {
  EXPECT_EQ(DeriveTabCaptureState(true, false, true), TabCaptureState::kOwnTab);
  EXPECT_EQ(DeriveTabCaptureState(true, false, false), TabCaptureState::kRecording);
}

TEST(EmCaptureStateTest, PauseWinsAndIsNotStopped) {
  // A paused document is not listening, so only the pause flag tells it apart.
  EXPECT_EQ(DeriveTabCaptureState(false, true, true), TabCaptureState::kPaused);
  EXPECT_EQ(DeriveTabCaptureState(true, true, false), TabCaptureState::kPaused);
}

TEST(EmCaptureStateTest, ScopeLabelDistinguishesTabAudioFromMicrophone) {
  EXPECT_EQ(TabCaptureScopeLabel(TabCaptureState::kOwnTab,
                                 /*tab_audio_capturing=*/true),
            u"this tab's audio only");
  EXPECT_EQ(TabCaptureScopeLabel(TabCaptureState::kOwnTab,
                                 /*tab_audio_capturing=*/false),
            u"microphone on this tab");
  EXPECT_EQ(TabCaptureScopeLabel(TabCaptureState::kPaused,
                                 /*tab_audio_capturing=*/true),
            u"this tab's audio paused");
  EXPECT_EQ(TabCaptureScopeLabel(TabCaptureState::kPaused,
                                 /*tab_audio_capturing=*/false),
            u"microphone paused on this tab");
  EXPECT_EQ(TabCaptureScopeLabel(TabCaptureState::kRecording,
                                 /*tab_audio_capturing=*/true),
            u"another tab");
  EXPECT_EQ(TabCaptureScopeLabel(TabCaptureState::kStopped,
                                 /*tab_audio_capturing=*/false),
            u"");
}

}  // namespace
}  // namespace magican::em
