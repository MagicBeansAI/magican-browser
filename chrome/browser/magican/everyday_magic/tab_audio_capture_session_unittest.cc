// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/tab_audio_capture_session.h"

#include "base/functional/callback_helpers.h"
#include "base/test/task_environment.h"
#include "chrome/browser/magican/everyday_magic/tab_audio_input_ipc.h"
#include "media/base/audio_bus.h"
#include "media/base/audio_glitch_info.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::em {

TEST(TabAudioCaptureSessionTest, OnlyQueuesPcmForTheCurrentAudioInterval) {
  base::test::TaskEnvironment tasks;
  auto session = TabAudioCaptureSession::Create();
  session->ui_runner_ = base::SequencedTaskRunner::GetCurrentDefault();
  session->ui_weak_self_ = session->weak_factory_.GetWeakPtr();
  session->on_state_ = base::DoNothing();
  session->state_ = TabAudioCaptureSession::State::kStarting;
  session->audio_interval_.store(1);
  session->capturing_.store(true);
  auto bus = media::AudioBus::Create(1, kTabAudioChunkFrames);
  bus->Zero();

  session->Capture(bus.get(), {}, {}, 1.0);
  tasks.RunUntilIdle();
  ASSERT_EQ(1u, session->queued_chunks_.size());
  EXPECT_EQ(kTabAudioChunkFrames * 2u, session->queued_chunks_.front().size());

  // This task is already posted when Pause ends its interval.
  session->Capture(bus.get(), {}, {}, 1.0);
  session->Pause();
  session->state_ = TabAudioCaptureSession::State::kRecording;
  session->audio_interval_.fetch_add(1);
  session->capturing_.store(true);
  tasks.RunUntilIdle();
  EXPECT_TRUE(session->queued_chunks_.empty());

  session->Capture(bus.get(), {}, {}, 1.0);
  tasks.RunUntilIdle();
  EXPECT_EQ(1u, session->queued_chunks_.size());
  session->Stop();
  EXPECT_TRUE(session->queued_chunks_.empty());
}

TEST(TabAudioInputIPCTest, CloseRetiresThePreviousFactoryReply) {
  base::test::TaskEnvironment tasks;
  TabAudioInputIPC ipc({}, base::UnguessableToken::Create());
  auto previous_attempt = ipc.weak_factory_.GetWeakPtr();
  ASSERT_TRUE(previous_attempt);

  ipc.CloseStream();
  auto current_attempt = ipc.weak_factory_.GetWeakPtr();
  EXPECT_FALSE(previous_attempt);
  EXPECT_TRUE(current_attempt);
}

}  // namespace magican::em
