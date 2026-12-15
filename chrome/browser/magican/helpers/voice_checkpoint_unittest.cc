// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/voice_checkpoint.h"
#include "chrome/browser/magican/helpers/tutor_coach_action.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::helpers {
namespace {

TEST(TutorCoachActionTest, AdmitsOnlyTheVisibleCurrentStep) {
  base::DictValue visible = base::DictValue()
                                .Set("lessonId", "lesson-1")
                                .Set("stepId", "step-2")
                                .Set("tabRevision", "rev-9")
                                .Set("presentationGeneration", 7.0);
  base::DictValue stop = base::DictValue()
                             .Set("lesson_id", "lesson-1")
                             .Set("tab_revision", "rev-9")
                             .Set("presentation_generation", 7.0);
  EXPECT_TRUE(CoachActionAdmitsCurrentStep(visible, stop));
  base::DictValue skip = stop.Clone().Set("step_id", "step-2");
  EXPECT_TRUE(CoachActionAdmitsCurrentStep(visible, skip));
  EXPECT_FALSE(CoachActionAdmitsCurrentStep(
      visible, skip.Clone().Set("step_id", "step-1")));
  EXPECT_FALSE(CoachActionAdmitsCurrentStep(
      visible, stop.Clone().Set("presentation_generation", 6.0)));
  EXPECT_FALSE(CoachActionAdmitsCurrentStep(
      visible, stop.Clone().Set("tab_revision", "rev-8")));
  EXPECT_FALSE(CoachActionAdmitsCurrentStep(
      visible, stop.Clone().Set("lesson_id", "lesson-2")));
  visible.Set("stageId", "stage-1");
  EXPECT_TRUE(CoachActionAdmitsCurrentStep(
      visible, stop.Clone().Set("stage_id", "stage-1")));
  EXPECT_FALSE(CoachActionAdmitsCurrentStep(
      visible, stop.Clone().Set("stage_id", "stage-2")));
  visible.Remove("stageId");
  // The shared predicate treats an omitted stage as optional; the Stop
  // handler in surfaces_mac.mm rejects a missing stageId before calling it.
  EXPECT_TRUE(CoachActionAdmitsCurrentStep(visible, stop));
  EXPECT_FALSE(CoachActionAdmitsCurrentStep(
      visible, stop.Clone().Set("stage_id", "stage-1")));
  EXPECT_FALSE(CoachActionAdmitsCurrentStep(base::DictValue(), stop));
}

TEST(VoiceUiBridgeTest, WorkingTapNeedsAnAcceptedHelperDuty) {
  auto ui = base::MakeRefCounted<VoiceUiBridge>();
  EXPECT_FALSE(ui->VoiceShortcutActive(/*tap_active=*/true));

  ui->SetVoiceShortcutReady(true);
  EXPECT_TRUE(ui->VoiceShortcutActive(/*tap_active=*/true));
  EXPECT_FALSE(ui->VoiceShortcutActive(/*tap_active=*/false));

  ui->SetVoiceShortcutReady(false);
  EXPECT_FALSE(ui->VoiceShortcutActive(/*tap_active=*/true));
}

class WakeCheckpointTest : public testing::Test {
 protected:
  void SetUp() override {
    checkpoint_.OnMicrophoneStatus("granted");
    ASSERT_TRUE(checkpoint_.Start(request_, {}));
    ASSERT_EQ(WakeArms(), 1);
  }

  int WakeArms() const {
    return std::ranges::count(methods_, "voice.wake.arm");
  }

  void VoiceError(std::string_view code) {
    checkpoint_.OnEvent(
        {Message::Kind::kEvent, 0, "voice.error",
         base::DictValue().Set("lease", lease_).Set("code", code)});
  }

  void OrbCommand(std::string_view command) {
    checkpoint_.OnEvent(
        {Message::Kind::kEvent, 0, "voice.orb.control",
         base::DictValue().Set("lease", "orb-lease").Set("command", command)});
  }

  std::optional<Message> Request(std::string method, base::DictValue params) {
    methods_.push_back(method);
    if (method == "voice.acquire") {
      lease_ = *params.FindString("lease");
    }
    if (const auto* transition = params.FindDict("transition")) {
      actions_.push_back(*transition->FindString("action"));
    }
    if (const auto* gesture = params.FindString("gesture")) {
      gestures_.push_back(*gesture);
      if (*gesture == "cancel" && refuse_cancel_) {
        return Message{Message::Kind::kError, 1, {}, {}};
      }
    }
    return Message{Message::Kind::kResult, 1, {}, {}};
  }

  bool Send(Message message) {
    if (const auto* gesture = message.payload.FindString("gesture")) {
      gestures_.push_back(*gesture);
    }
    return true;
  }

  bool Poll() { return checkpoint_.Poll(request_, send_); }

  const scoped_refptr<WakeRecovery> wake_recovery_ =
      base::MakeRefCounted<WakeRecovery>();
  VoiceCheckpoint checkpoint_{"wake", "hey assistant",
                              base::MakeRefCounted<GestureQueue>(), "orb-lease",
                              wake_recovery_};
  VoiceCheckpoint::Request request_ =
      base::BindRepeating(&WakeCheckpointTest::Request, base::Unretained(this));
  VoiceCheckpoint::SendEvent send_ =
      base::BindRepeating(&WakeCheckpointTest::Send, base::Unretained(this));
  std::string lease_;
  std::vector<std::string> methods_;
  std::vector<std::string> actions_;
  std::vector<std::string> gestures_;
  bool refuse_cancel_ = false;
};

std::vector<bool>& PowerHolds() {
  static base::NoDestructor<std::vector<bool>> holds;
  return *holds;
}

class ScopedPowerHoldCapture {
 public:
  ScopedPowerHoldCapture() {
    PowerHolds().clear();
    RegisterVoicePowerHold(
        base::BindRepeating([](bool held) { PowerHolds().push_back(held); }));
  }
  ~ScopedPowerHoldCapture() { RegisterVoicePowerHold({}); }
};

TEST_F(WakeCheckpointTest, HoldsTheMacAwakeWhileArmedForTheWakePhrase) {
  ScopedPowerHoldCapture capture;
  ASSERT_TRUE(Poll());
  ASSERT_TRUE(Poll());
  EXPECT_EQ(PowerHolds(), std::vector<bool>({true}));

  // A normal end rearms in the same poll: the hold is not dropped.
  VoiceError("capture_ended");
  ASSERT_TRUE(Poll());
  ASSERT_TRUE(Poll());
  EXPECT_EQ(PowerHolds(), std::vector<bool>({true}));

  VoiceError("microphone_lost");
  ASSERT_TRUE(Poll());
  ASSERT_TRUE(Poll());
  EXPECT_EQ(PowerHolds(), std::vector<bool>({true, false}));
}

TEST_F(WakeCheckpointTest, ADestroyedCheckpointReleasesItsHold) {
  ScopedPowerHoldCapture capture;
  {
    VoiceCheckpoint replacement(
        "wake", "hey assistant", base::MakeRefCounted<GestureQueue>(),
        "orb-lease", base::MakeRefCounted<WakeRecovery>());
    replacement.OnMicrophoneStatus("granted");
    ASSERT_TRUE(replacement.Start(request_, {}));
    ASSERT_TRUE(replacement.Poll(request_, send_));
    EXPECT_EQ(PowerHolds(), std::vector<bool>({true}));
  }
  EXPECT_EQ(PowerHolds(), std::vector<bool>({true, false}));
}

TEST_F(WakeCheckpointTest, FailedWakeDoesNotLoopOrRearmOnUnchangedGrant) {
  for (const auto* code :
       {"device_unavailable", "microphone_lost", "wake_model_failed"}) {
    VoiceError(code);
    ASSERT_TRUE(Poll());
  }
  checkpoint_.OnMicrophoneStatus("granted");
  OrbCommand("orb_cancel_conversation");
  ASSERT_TRUE(Poll());
  EXPECT_EQ(WakeArms(), 1);
  EXPECT_TRUE(std::ranges::contains(actions_, "microphone_lost"));
  EXPECT_TRUE(std::ranges::contains(actions_, "session_failed"));
  EXPECT_TRUE(std::ranges::contains(gestures_, "cancel"));

  OrbCommand("orb_resume");
  ASSERT_TRUE(Poll());
  EXPECT_EQ(WakeArms(), 2);
}

TEST_F(WakeCheckpointTest, ChangedGrantAllowsOneRearmAfterFailure) {
  VoiceError("microphone_lost");
  ASSERT_TRUE(Poll());
  checkpoint_.OnMicrophoneStatus("missing");
  ASSERT_TRUE(Poll());
  EXPECT_EQ(WakeArms(), 1);

  checkpoint_.OnMicrophoneStatus("granted");
  ASSERT_TRUE(Poll());
  ASSERT_TRUE(Poll());
  EXPECT_EQ(WakeArms(), 2);
}

TEST_F(WakeCheckpointTest, CaptureLimitIsANormalEnd) {
  VoiceError("capture_ended");
  ASSERT_TRUE(Poll());
  EXPECT_EQ(WakeArms(), 2);
  EXPECT_TRUE(std::ranges::contains(actions_, "end"));
}

TEST_F(WakeCheckpointTest, RefusedCaptureStopRequiresDisconnectBeforeRearm) {
  refuse_cancel_ = true;
  VoiceError("capture_ended");
  EXPECT_FALSE(Poll());
  EXPECT_EQ(WakeArms(), 1);
}

TEST_F(WakeCheckpointTest, RestartDoesNotResetWakeFailure) {
  VoiceError("wake_model_failed");
  ASSERT_TRUE(Poll());

  VoiceCheckpoint replacement("wake", "hey assistant",
                              base::MakeRefCounted<GestureQueue>(), "orb-lease",
                              wake_recovery_);
  replacement.OnMicrophoneStatus("granted");
  ASSERT_TRUE(replacement.Start(request_, {}));
  ASSERT_TRUE(replacement.Poll(request_, send_));
  EXPECT_EQ(WakeArms(), 1);
}

TEST(VoiceCheckpointTest, SpeechCaptionRequiresTheCurrentReleasedRecording) {
  auto gestures = base::MakeRefCounted<GestureQueue>();
  VoiceCheckpoint checkpoint("speech", "", gestures, "orb-lease",
                             base::MakeRefCounted<WakeRecovery>());
  std::string lease;
  std::string recording;
  std::string transcribing;
  std::vector<std::string> captions;
  auto transcript = [&](std::string_view id, std::string_view text) {
    checkpoint.OnEvent({Message::Kind::kEvent, 0, "voice.transcript",
                        base::DictValue()
                            .Set("lease", lease)
                            .Set("recording_id", id)
                            .Set("transcript", text)});
  };
  VoiceCheckpoint::Request request = base::BindLambdaForTesting(
      [&](std::string method, base::DictValue params) -> std::optional<Message> {
        base::DictValue payload;
        if (method == "voice.acquire") {
          lease = *params.FindString("lease");
        } else if (method == "voice.mic.status") {
          payload.Set("microphone", "granted");
        } else if (method == "voice.speech.record") {
          recording = *params.FindString("recording_id");
        } else if (method == "voice.speech.transcribe") {
          transcribing = *params.FindString("recording_id");
        } else if (method == "voice.speech.cancel") {
          transcript(transcribing, "arrived during cancellation");
        } else if (method == "surface.event") {
          captions.push_back(*params.FindDict("payload")->FindString("text"));
        }
        return Message{Message::Kind::kResult, 1, {}, std::move(payload)};
      });
  const auto send = base::BindRepeating([](Message) { return true; });
  auto gesture = [&](VoiceGesture event) {
    gestures->Push(event);
    return checkpoint.Poll(request, send);
  };

  ASSERT_TRUE(checkpoint.Start(request, {}));
  ASSERT_TRUE(gesture(VoiceGesture::kHoldStart));
  ASSERT_FALSE(recording.empty());
  const auto old = recording;
  ASSERT_TRUE(gesture(VoiceGesture::kHoldRelease));
  EXPECT_EQ(transcribing, old);
  transcript(old, "already buffered");
  ASSERT_TRUE(gesture(VoiceGesture::kCancel));
  EXPECT_TRUE(captions.empty());

  ASSERT_TRUE(gesture(VoiceGesture::kHoldStart));
  ASSERT_NE(recording, old);
  transcript(old, "arrived during the next hold");
  transcript(recording, "arrived before release");
  ASSERT_TRUE(checkpoint.Poll(request, send));
  EXPECT_TRUE(captions.empty());

  ASSERT_TRUE(gesture(VoiceGesture::kHoldRelease));
  EXPECT_EQ(transcribing, recording);
  transcript(old, "arrived after the next release");
  transcript(recording, "current final");
  transcript(recording, "duplicate final");
  ASSERT_TRUE(checkpoint.Poll(request, send));
  EXPECT_EQ(captions, std::vector<std::string>{"current final"});
}

class RecordingCheckpointTest : public testing::Test {
 protected:
  enum class Reply {
    kAccept,
    kMissing,
    kSettled,
    kUnavailable,
    kMismatch,
    kRetired
  };

  base::test::TaskEnvironment task_environment_{
      base::test::TaskEnvironment::TimeSource::MOCK_TIME};

  void SetUp() override {
    checkpoint_.OnMicrophoneStatus("granted");
    ASSERT_TRUE(checkpoint_.Start(request_, {}));
  }

  std::optional<Message> Request(std::string method, base::DictValue params) {
    methods_.push_back(std::move(method));
    if (methods_.back() == "voice.acquire") {
      lease_ = *params.FindString("lease");
    }
    if (methods_.back() == "voice.recording.test") {
      const std::string* id = params.FindString("test_id");
      started_id_ = id ? *id : std::string();
    }
    if (methods_.back() == "voice.recording.test.stop") {
      return CodedReply(stop_reply_);
    }
    if (methods_.back() == "voice.recording.test.abort") {
      return CodedReply(abort_reply_);
    }
    return Message{Message::Kind::kResult, 1, {}, {}};
  }

  std::optional<Message> CodedReply(Reply reply) const {
    switch (reply) {
      case Reply::kAccept:
        return Message{Message::Kind::kResult, 1, {}, {}};
      case Reply::kMissing:
        return std::nullopt;
      case Reply::kSettled:
        return Message{Message::Kind::kError,
                       1,
                       {},
                       base::DictValue().Set("code", "recording_test_settled")};
      case Reply::kUnavailable:
        return Message{Message::Kind::kError,
                       1,
                       {},
                       base::DictValue().Set("code", "voice_unavailable")};
      case Reply::kMismatch:
        return Message{
            Message::Kind::kError,
            1,
            {},
            base::DictValue().Set("code", "recording_test_mismatch")};
      case Reply::kRetired:
        return Message{
            Message::Kind::kError,
            1,
            {},
            base::DictValue().Set("code", "recording_runtime_retired")};
    }
    return std::nullopt;
  }

  bool Send(Message message) { return true; }

  bool Poll() { return checkpoint_.Poll(request_, send_); }

  bool Begin() {
    // BindLambdaForTesting returns a repeating callback. The bridge takes
    // the once callback it stores for the single completion.
    VoiceUiBridge::RecordingDone done =
        base::BindLambdaForTesting([this](base::DictValue result) {
          ++completions_;
          last_ok_ = result.FindBool("ok").value_or(false);
          if (const std::string* error = result.FindString("error")) {
            last_error_ = *error;
          }
        });
    return ui_->BeginRecordingTest(&done, &test_id_);
  }

  void Ready(std::string_view test_id) {
    checkpoint_.OnEvent({Message::Kind::kEvent, 0, "voice.recording.test",
                         base::DictValue()
                             .Set("lease", lease_)
                             .Set("test_id", std::string(test_id))
                             .Set("audio_bytes", 80)
                             .Set("playback_ok", true)});
  }

  scoped_refptr<VoiceUiBridge> ui_ = base::MakeRefCounted<VoiceUiBridge>();
  const scoped_refptr<WakeRecovery> wake_recovery_ =
      base::MakeRefCounted<WakeRecovery>();
  VoiceCheckpoint checkpoint_{"speech",
                              "",
                              base::MakeRefCounted<GestureQueue>(),
                              "",
                              wake_recovery_,
                              false,
                              nullptr,
                              ui_};
  VoiceCheckpoint::Request request_ =
      base::BindRepeating(&RecordingCheckpointTest::Request,
                          base::Unretained(this));
  VoiceCheckpoint::SendEvent send_ =
      base::BindRepeating(&RecordingCheckpointTest::Send,
                          base::Unretained(this));
  std::string lease_;
  std::string test_id_;
  std::string started_id_;
  std::vector<std::string> methods_;
  Reply stop_reply_ = Reply::kAccept;
  Reply abort_reply_ = Reply::kSettled;
  int completions_ = 0;
  bool last_ok_ = false;
  std::string last_error_;
};

TEST_F(RecordingCheckpointTest, StopRefusalWaitsForAbortBeforeItFinishes) {
  ASSERT_TRUE(Begin());
  ASSERT_TRUE(Poll());
  EXPECT_EQ(started_id_, test_id_);
  ui_->ExpireRecordingTest(test_id_);
  stop_reply_ = Reply::kMismatch;
  ASSERT_TRUE(Poll());
  EXPECT_EQ(completions_, 0);
  EXPECT_FALSE(Begin());
  EXPECT_TRUE(std::ranges::contains(methods_, "voice.recording.test.stop"));
  ASSERT_TRUE(Poll());
  EXPECT_EQ(completions_, 1);
  EXPECT_FALSE(last_ok_);
  EXPECT_EQ(last_error_, "The recording test timed out.");
  EXPECT_TRUE(std::ranges::contains(methods_, "voice.recording.test.abort"));
}

TEST_F(RecordingCheckpointTest, UnavailableStopDoesNotFinishOrResume) {
  ASSERT_TRUE(Begin());
  ASSERT_TRUE(Poll());
  ui_->ExpireRecordingTest(test_id_);
  stop_reply_ = Reply::kUnavailable;
  EXPECT_FALSE(Poll());
  EXPECT_EQ(completions_, 0);
  EXPECT_FALSE(std::ranges::contains(methods_, "voice.recording.test.abort"));
}

TEST_F(RecordingCheckpointTest, TimeoutKeepsTheCallbackForTheMatchingEvent) {
  ASSERT_TRUE(Begin());
  ASSERT_TRUE(Poll());
  const std::string first = test_id_;
  ui_->ExpireRecordingTest(first);
  EXPECT_EQ(completions_, 0);
  EXPECT_FALSE(Begin());
  Ready(first);
  EXPECT_EQ(completions_, 1);
  EXPECT_TRUE(last_ok_);

  ASSERT_TRUE(Begin());
  const std::string second = test_id_;
  ASSERT_NE(second, first);
  ASSERT_TRUE(Poll());
  Ready(first);
  EXPECT_EQ(completions_, 1);
  Ready(second);
  EXPECT_EQ(completions_, 2);
  EXPECT_TRUE(last_ok_);
}

TEST_F(RecordingCheckpointTest, AcceptedAbortWaitsForTheCorrelatedEvent) {
  ASSERT_TRUE(Begin());
  ASSERT_TRUE(Poll());
  ui_->ExpireRecordingTest(test_id_);
  stop_reply_ = Reply::kMismatch;
  abort_reply_ = Reply::kAccept;
  ASSERT_TRUE(Poll());
  ASSERT_TRUE(Poll());
  EXPECT_EQ(completions_, 0);
  EXPECT_FALSE(Begin());

  checkpoint_.OnEvent({Message::Kind::kEvent, 0, "voice.recording.test",
                       base::DictValue()
                           .Set("lease", lease_)
                           .Set("test_id", "older-test")
                           .Set("cancelled", true)});
  EXPECT_EQ(completions_, 0);

  checkpoint_.OnEvent({Message::Kind::kEvent, 0, "voice.recording.test",
                       base::DictValue()
                           .Set("lease", lease_)
                           .Set("test_id", test_id_)
                           .Set("cancelled", true)});
  EXPECT_EQ(completions_, 1);
  EXPECT_FALSE(last_ok_);
  EXPECT_EQ(last_error_, "The recording test timed out.");
  ASSERT_TRUE(Begin());
}

TEST_F(RecordingCheckpointTest, RetiredAbortReacquiresBeforeTheNextCommand) {
  ASSERT_TRUE(Begin());
  ASSERT_TRUE(Poll());
  const auto acquires = std::ranges::count(methods_, "voice.acquire");
  ui_->ExpireRecordingTest(test_id_);
  stop_reply_ = Reply::kMismatch;
  abort_reply_ = Reply::kAccept;
  ASSERT_TRUE(Poll());
  ASSERT_TRUE(Poll());
  EXPECT_EQ(completions_, 0);
  EXPECT_FALSE(Begin());

  task_environment_.FastForwardBy(base::Seconds(3));
  abort_reply_ = Reply::kRetired;
  ASSERT_TRUE(Poll());
  EXPECT_EQ(completions_, 1);
  EXPECT_FALSE(last_ok_);
  EXPECT_EQ(last_error_, "The recording test timed out.");
  EXPECT_EQ(std::ranges::count(methods_, "voice.acquire"), acquires + 1);

  ASSERT_TRUE(Begin());
  ASSERT_TRUE(Poll());
  EXPECT_EQ(started_id_, test_id_);
  Ready(test_id_);
  EXPECT_EQ(completions_, 2);
  EXPECT_TRUE(last_ok_);
}

TEST_F(RecordingCheckpointTest, BeginRefusesWhileACallbackIsOutstanding) {
  ASSERT_TRUE(Begin());
  EXPECT_FALSE(Begin());
  ASSERT_TRUE(Poll());
  Ready(test_id_);
  EXPECT_EQ(completions_, 1);
  ASSERT_TRUE(Begin());
}

TEST(VoiceTutorFocusTest, DrawFocusReachesTheBridgeWithoutATransport) {
  auto ui = base::MakeRefCounted<VoiceUiBridge>();
  VoiceCheckpoint checkpoint(
      "wake", "hey assistant", base::MakeRefCounted<GestureQueue>(), "",
      base::MakeRefCounted<WakeRecovery>(), false, nullptr, ui);
  const auto focus = [&](bool active, std::string_view lease,
                         std::string_view owner) {
    checkpoint.OnEvent({Message::Kind::kEvent, 0, "voice.tutor.focus",
                        base::DictValue()
                            .Set("lease", std::string(lease))
                            .Set("owner", std::string(owner))
                            .Set("active", active)});
  };
  focus(true, "draw-lease", "tutor");
  EXPECT_TRUE(ui->tutor_focus());
  focus(false, "other-lease", "tutor");
  EXPECT_TRUE(ui->tutor_focus());
  ui->SetTutorFocus(true);
  focus(false, "draw-lease", "stage");
  EXPECT_TRUE(ui->tutor_focus());
  ui->SetTutorFocus(false);
  EXPECT_FALSE(ui->tutor_focus());
  focus(true, "draw-lease", "page");
  EXPECT_FALSE(ui->tutor_focus());
  focus(true, "draw lease", "tutor");
  EXPECT_FALSE(ui->tutor_focus());
}

TEST(VoiceTutorFocusTest, DisconnectClearsBothFocusBits) {
  auto ui = base::MakeRefCounted<VoiceUiBridge>();
  ui->SetTutorFocus(true);
  {
    VoiceCheckpoint checkpoint(
        "wake", "hey assistant", base::MakeRefCounted<GestureQueue>(), "",
        base::MakeRefCounted<WakeRecovery>(), false, nullptr, ui);
    checkpoint.OnEvent({Message::Kind::kEvent, 0, "voice.tutor.focus",
                        base::DictValue()
                            .Set("lease", "draw-lease")
                            .Set("owner", "tutor")
                            .Set("active", true)});
    EXPECT_TRUE(ui->tutor_focus());
  }
  EXPECT_FALSE(ui->tutor_focus());
}

}  // namespace
}  // namespace magican::helpers
