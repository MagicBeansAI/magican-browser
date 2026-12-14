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

TEST(EmCaptureStateTest, ScopeLabelDistinguishesTabAudioFromPageObservation) {
  const auto own_tab_page_observation =
      DeriveTabCaptureState(/*listening=*/true, /*paused=*/false,
                            /*active_tab=*/true);
  ASSERT_EQ(own_tab_page_observation, TabCaptureState::kOwnTab);
  EXPECT_EQ(TabCaptureScopeLabel(own_tab_page_observation,
                                 /*tab_audio_capturing=*/true),
            u"this tab's audio only");
  EXPECT_EQ(TabCaptureScopeLabel(own_tab_page_observation,
                                 /*tab_audio_capturing=*/false),
            u"page activity on this tab");

  const auto paused_page_observation =
      DeriveTabCaptureState(/*listening=*/false, /*paused=*/true,
                            /*active_tab=*/true);
  ASSERT_EQ(paused_page_observation, TabCaptureState::kPaused);
  EXPECT_EQ(TabCaptureScopeLabel(paused_page_observation,
                                 /*tab_audio_capturing=*/true),
            u"this tab's audio paused");
  EXPECT_EQ(TabCaptureScopeLabel(paused_page_observation,
                                 /*tab_audio_capturing=*/false),
            u"page activity paused");

  EXPECT_EQ(TabCaptureScopeLabel(TabCaptureState::kRecording,
                                 /*tab_audio_capturing=*/true),
            u"audio from another tab only");
  EXPECT_EQ(BackgroundTabCaptureScopeLabel(/*paused=*/false),
            u"audio from another tab only");
  EXPECT_EQ(BackgroundTabCaptureScopeLabel(/*paused=*/true),
            u"audio from another tab paused");
  EXPECT_EQ(TabCaptureScopeLabel(TabCaptureState::kStopped,
                                 /*tab_audio_capturing=*/false),
            u"");
}

TEST(EmCaptureStateTest, RecordingIndicatorAndControlsUseTheAudioSession) {
  const auto audio_id = base::UnguessableToken::Create();
  const TabCaptureSnapshot page{TabCaptureState::kOwnTab, {}};
  const TabCaptureSnapshot recording{TabCaptureState::kOwnTab, audio_id};
  const TabCaptureSnapshot paused{TabCaptureState::kPaused, audio_id};
  const TabCaptureSnapshot replacement{TabCaptureState::kOwnTab,
                                       base::UnguessableToken::Create()};

  EXPECT_FALSE(page.audio_recording());
  EXPECT_TRUE(recording.audio_recording());
  EXPECT_TRUE(paused.has_audio());
  EXPECT_FALSE(paused.audio_recording());
  EXPECT_NE(recording, replacement);
  EXPECT_NE(paused, recording);
}

TEST(EmCaptureStateTest, BackgroundAdmissionRequiresLiveSessionAndFrame) {
  EXPECT_TRUE(IsControllableBackgroundCapture(
      /*tab_audio_active=*/true, /*has_primary_frame=*/true));
  EXPECT_FALSE(IsControllableBackgroundCapture(
      /*tab_audio_active=*/false, /*has_primary_frame=*/true));
  EXPECT_FALSE(IsControllableBackgroundCapture(
      /*tab_audio_active=*/true, /*has_primary_frame=*/false));
  EXPECT_FALSE(IsControllableBackgroundCapture(
      /*tab_audio_active=*/false, /*has_primary_frame=*/false));
}

}  // namespace
}  // namespace magican::em
