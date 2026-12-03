// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/voice_checkpoint.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::helpers {
namespace {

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

}  // namespace
}  // namespace magican::helpers
