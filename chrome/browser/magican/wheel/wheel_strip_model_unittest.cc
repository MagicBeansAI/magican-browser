// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_strip_model.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::wheel {
namespace {

WheelStripInput Driving() {
  WheelStripInput input;
  input.wheel_ui_enabled = true;
  input.provider_installed = true;
  input.driver = WheelDriver::kMagican;
  input.window_active = true;
  input.tab_visible = true;
  return input;
}

TEST(WheelStripModelTest, PeerHoldsTheWheelWithTakeOverUnavailable) {
  WheelStripInput input = Driving();
  input.driver = WheelDriver::kPeer;
  const auto decision = DecideWheelStrip(input);
  EXPECT_EQ(decision.message, "A peer has the wheel");
  EXPECT_EQ(decision.detail, "Another device or person drives this tab.");
  // Take over is shown but cannot complete: retiring the peer through its
  // admitted authority does not exist yet.
  EXPECT_EQ(decision.action, WheelStripAction::kTakeOver);
  EXPECT_FALSE(decision.action_enabled);
  EXPECT_EQ(decision.disabled_reason, "The peer still holds the wheel");
}

TEST(WheelStripModelTest, PeerNameReplacesTheAnonymousDetail) {
  WheelStripInput input = Driving();
  input.driver = WheelDriver::kPeer;
  input.peer_name = "Asha's MacBook";
  const auto decision = DecideWheelStrip(input);
  EXPECT_EQ(decision.message, "A peer has the wheel");
  EXPECT_EQ(decision.detail, "Asha's MacBook");
  EXPECT_EQ(decision.action, WheelStripAction::kTakeOver);
  EXPECT_FALSE(decision.action_enabled);
  EXPECT_EQ(decision.disabled_reason, "The peer still holds the wheel");
}

TEST(WheelStripModelTest, UncertainPeerReleaseCanRetryTheSameRequest) {
  WheelStripInput input = Driving();
  input.driver = WheelDriver::kPeer;
  input.control_connected = true;
  input.peer_release_available = true;
  input.peer_takeover_state = PeerTakeoverState::kUncertain;
  const auto decision = DecideWheelStrip(input);
  EXPECT_EQ(decision.message, "Peer release is not yet confirmed");
  EXPECT_TRUE(decision.action_enabled);
  EXPECT_TRUE(decision.disabled_reason.empty());
  EXPECT_EQ(CallFor(decision), WheelStripCall::kTakeOver);
}

TEST(WheelStripModelTest, PeerNameStaysOffAnotherDriver) {
  WheelStripInput input = Driving();
  input.peer_name = "Asha's MacBook";
  const auto decision = DecideWheelStrip(input);
  EXPECT_EQ(decision.message, "Magican has the wheel");
  EXPECT_TRUE(decision.detail.empty());
}

TEST(WheelStripModelTest, NamesTheAdmittedLessonDriverTutor) {
  WheelStripInput input = Driving();
  input.tutor = true;
  const auto decision = DecideWheelStrip(input);
  EXPECT_EQ(decision.message, "Tutor has the wheel");
}

TEST(WheelStripModelTest, EarAudioAndConsentKeepTheirControlsWhileSharing) {
  using Ear = WheelEarCapture;
  EXPECT_FALSE(ShowsBrowserSharing(true, true, Ear::kRecordingAudio));
  EXPECT_FALSE(ShowsBrowserSharing(true, true, Ear::kPausedAudio));
  EXPECT_FALSE(ShowsBrowserSharing(true, true, Ear::kDisclosure));
  EXPECT_TRUE(ShowsBrowserSharing(true, true, Ear::kPageActivity));
  EXPECT_TRUE(ShowsBrowserSharing(true, false, Ear::kRecordingAudio));
  EXPECT_FALSE(ShowsBrowserSharing(false, true, Ear::kPageActivity));
}

TEST(WheelStripModelTest, ExistingNeedsYouRowSettlesOnlyOnEntry) {
  EXPECT_TRUE(ExistingWheelRowEntersNeedsYou(true, true, false, true));
  EXPECT_FALSE(ExistingWheelRowEntersNeedsYou(true, true, true, true));
  EXPECT_FALSE(ExistingWheelRowEntersNeedsYou(true, true, true, false));
  EXPECT_FALSE(ExistingWheelRowEntersNeedsYou(true, true, false, false));
  EXPECT_FALSE(ExistingWheelRowEntersNeedsYou(false, true, false, true));
  EXPECT_FALSE(ExistingWheelRowEntersNeedsYou(true, false, false, true));
}

TEST(WheelStripModelTest, HiddenWithoutPhase3OrAProvider) {
  WheelStripInput input = Driving();
  input.wheel_ui_enabled = false;
  EXPECT_FALSE(DecideWheelStrip(input).visible);
  input.wheel_ui_enabled = true;
  input.provider_installed = false;
  EXPECT_FALSE(DecideWheelStrip(input).visible);
}

TEST(WheelStripModelTest, ForeignControlIsIndependentOfTheWheelProvider) {
  WheelStripInput input;
  input.wheel_ui_enabled = true;
  input.foreign_control = true;
  const auto notice = DecideWheelStrip(input);
  EXPECT_TRUE(notice.visible);
  EXPECT_TRUE(notice.foreign_control);
  EXPECT_TRUE(notice.message.empty());
  EXPECT_EQ(CallFor(notice), WheelStripCall::kNone);

  input.wheel_ui_enabled = false;
  EXPECT_FALSE(DecideWheelStrip(input).visible);
}

TEST(WheelStripModelTest, ForeignControlKeepsTheSubmissionGuard) {
  WheelStripInput input = Driving();
  input.foreign_control = true;
  input.submission_request_id = "req-1";
  const auto notice = DecideWheelStrip(input);
  EXPECT_TRUE(notice.foreign_control);
  EXPECT_TRUE(notice.guard);
  EXPECT_EQ(CallFor(notice), WheelStripCall::kNone);
}

TEST(WheelStripModelTest, TakeOverCallsOnlyWhenTheWindowAndTabAreReady) {
  const WheelStripDecision ready = DecideWheelStrip(Driving());
  EXPECT_EQ(ready.action, WheelStripAction::kTakeOver);
  EXPECT_TRUE(ready.action_enabled);
  EXPECT_EQ(CallFor(ready), WheelStripCall::kTakeOver);
  EXPECT_EQ(ready.message, "Magican has the wheel");

  WheelStripInput inactive = Driving();
  inactive.window_active = false;
  const WheelStripDecision denied = DecideWheelStrip(inactive);
  EXPECT_EQ(denied.action, WheelStripAction::kTakeOver);
  EXPECT_FALSE(denied.action_enabled);
  EXPECT_EQ(denied.disabled_reason, "The window is not active");
  EXPECT_EQ(CallFor(denied), WheelStripCall::kNone);

  WheelStripInput hidden = Driving();
  hidden.tab_visible = false;
  const WheelStripDecision tab = DecideWheelStrip(hidden);
  EXPECT_FALSE(tab.action_enabled);
  EXPECT_EQ(tab.disabled_reason, "The tab is not visible");
  EXPECT_EQ(CallFor(tab), WheelStripCall::kNone);
}

TEST(WheelStripModelTest, HandBackAndResumeAreTheResumeCall) {
  WheelStripInput held = Driving();
  held.driver = WheelDriver::kYou;
  held.user_hold = true;
  held.control_connected = true;
  held.resume_available = true;
  const WheelStripDecision hand = DecideWheelStrip(held);
  EXPECT_EQ(hand.action, WheelStripAction::kHandBack);
  EXPECT_EQ(CallFor(hand), WheelStripCall::kResume);
  EXPECT_EQ(hand.message, "You hold the wheel.");
  EXPECT_EQ(hand.detail, "What you type stays out of the tape.");

  held.user_hold = false;
  const WheelStripDecision resume = DecideWheelStrip(held);
  EXPECT_EQ(resume.action, WheelStripAction::kResume);
  EXPECT_EQ(CallFor(resume), WheelStripCall::kResume);
}

TEST(WheelStripModelTest, HandBackWaitsForTheConnectionAndAcknowledgment) {
  WheelStripInput input = Driving();
  input.driver = WheelDriver::kYou;
  input.user_hold = true;
  input.resume_available = true;
  EXPECT_EQ(CallFor(DecideWheelStrip(input)), WheelStripCall::kNone);

  input.control_connected = true;
  input.resume_pending = true;
  const auto pending = DecideWheelStrip(input);
  EXPECT_EQ(CallFor(pending), WheelStripCall::kNone);
  EXPECT_EQ(pending.message, "Handing back to Magican…");
  EXPECT_TRUE(pending.detail.empty());

  input.resume_pending = false;
  input.resume_available = false;
  EXPECT_EQ(CallFor(DecideWheelStrip(input)), WheelStripCall::kNone);

  input.resume_available = true;
  input.window_active = false;
  EXPECT_EQ(CallFor(DecideWheelStrip(input)), WheelStripCall::kNone);

  input.window_active = true;
  input.tab_visible = false;
  EXPECT_EQ(CallFor(DecideWheelStrip(input)), WheelStripCall::kNone);

  input.tab_visible = true;
  EXPECT_EQ(CallFor(DecideWheelStrip(input)), WheelStripCall::kResume);
}

TEST(WheelStripModelTest, SignInDirectsTheUserToTheExistingConfirmation) {
  WheelStripInput input = Driving();
  input.driver = WheelDriver::kNeedsYou;
  input.sign_in_handoff = true;
  const auto decision = DecideWheelStrip(input);
  EXPECT_EQ(decision.message, "Magican paused for a sign-in.");
  EXPECT_EQ(decision.detail,
            "Nobody holds the wheel. Sign in here, then confirm in Attention.");
  EXPECT_EQ(decision.action, WheelStripAction::kNone);
  EXPECT_EQ(CallFor(decision), WheelStripCall::kNone);
}

TEST(WheelStripModelTest, SignInAfterPeerReleaseKeepsTheRunsLink) {
  WheelStripInput input = Driving();
  input.driver = WheelDriver::kYou;
  input.user_hold = true;
  input.sign_in_handoff = true;
  input.control_connected = true;
  EXPECT_EQ(CallFor(DecideWheelStrip(input)), WheelStripCall::kNone);

  input.runs_item_available = true;
  const auto decision = DecideWheelStrip(input);
  EXPECT_EQ(decision.message, "You hold the wheel.");
  EXPECT_EQ(CallFor(decision), WheelStripCall::kOpenRuns);
}

TEST(WheelStripModelTest, NeedsYouDoesNotTakeTheWheelOrShowTheGuard) {
  WheelStripInput input = Driving();
  input.driver = WheelDriver::kNeedsYou;
  const WheelStripDecision decision = DecideWheelStrip(input);
  EXPECT_FALSE(decision.guard);
  EXPECT_EQ(decision.message, "Needs you");
  EXPECT_EQ(decision.action, WheelStripAction::kTakeOver);
  EXPECT_FALSE(decision.action_enabled);
  EXPECT_EQ(decision.disabled_reason, "Magican is waiting on you");
  EXPECT_EQ(CallFor(decision), WheelStripCall::kNone);
}

TEST(WheelStripModelTest, NeedsYouOpensOnlyTheExactRunsItem) {
  WheelStripInput input = Driving();
  input.driver = WheelDriver::kNeedsYou;
  input.runs_item_available = true;
  input.control_connected = true;
  const auto decision = DecideWheelStrip(input);
  EXPECT_EQ(CallFor(decision), WheelStripCall::kOpenRuns);
  EXPECT_EQ(decision.detail, "Nobody is driving this tab.");
  input.window_active = false;
  EXPECT_EQ(CallFor(DecideWheelStrip(input)), WheelStripCall::kNone);
  input.window_active = true;
  input.control_connected = false;
  EXPECT_EQ(CallFor(DecideWheelStrip(input)), WheelStripCall::kNone);
  input.control_connected = true;
  input.submission_request_id = "guard-item";
  input.review_available = true;
  EXPECT_EQ(CallFor(DecideWheelStrip(input)), WheelStripCall::kReview);
}

TEST(WheelStripModelTest, SubmissionGuardHidesTheWheelControls) {
  WheelStripInput input = Driving();
  input.submission_request_id = "req-1";
  const WheelStripDecision guard = DecideWheelStrip(input);
  EXPECT_TRUE(guard.visible);
  EXPECT_TRUE(guard.guard);
  EXPECT_EQ(guard.action, WheelStripAction::kReview);
  EXPECT_EQ(CallFor(guard), WheelStripCall::kNone);
  EXPECT_EQ(guard.message, "Submission guard · Agent stopped at Submit");

  input.control_connected = true;
  EXPECT_EQ(CallFor(DecideWheelStrip(input)), WheelStripCall::kNone);
  input.review_available = true;
  EXPECT_EQ(CallFor(DecideWheelStrip(input)), WheelStripCall::kReview);
  input.review_revealed = true;
  const auto revealed = DecideWheelStrip(input);
  EXPECT_TRUE(revealed.guard);
  EXPECT_EQ(CallFor(revealed), WheelStripCall::kOpenReview);
  EXPECT_EQ(revealed.detail,
            "The tab stays paused while you review in Attention.");
  input.window_active = false;
  EXPECT_EQ(CallFor(DecideWheelStrip(input)), WheelStripCall::kNone);
  input.window_active = true;

  input.submission_request_id = "";
  EXPECT_FALSE(DecideWheelStrip(input).guard);
  input.submission_request_id = std::nullopt;
  input.driver = WheelDriver::kNeedsYou;
  EXPECT_FALSE(DecideWheelStrip(input).guard);
}

TEST(WheelStripModelTest, TwoStatusStripsShareTheStackHeight) {
  EXPECT_EQ(kStatusStripRowDip, 42);
  EXPECT_EQ(kStatusStripArrivalDip, 8);
  EXPECT_EQ(StatusStripStackHeight(false, false), 0);
  EXPECT_EQ(StatusStripStackHeight(true, false), kStatusStripRowDip);
  EXPECT_EQ(StatusStripStackHeight(false, true), kStatusStripRowDip);
  EXPECT_EQ(StatusStripStackHeight(true, true), kStatusStripRowDip * 2);
}

TEST(WheelStripModelTest, StackArrivalMovesTransformWithoutResizingPage) {
  const int stacked_height = StatusStripStackHeight(true, true);
  EXPECT_EQ(stacked_height, 84);
  EXPECT_FLOAT_EQ(StatusStripSettleOffsetDip(0.0, /*still=*/false), -8.f);
  float previous = -8.f;
  for (double progress : {0.1, 0.25, 0.5, 0.75, 0.9}) {
    const float offset = StatusStripSettleOffsetDip(progress, /*still=*/false);
    EXPECT_GT(offset, previous);
    EXPECT_LE(offset, 0.f);
    previous = offset;
    // One resize to 84 DIP covers both bands for the whole settle.
    EXPECT_EQ(StatusStripStackHeight(true, true), stacked_height);
  }
  EXPECT_FLOAT_EQ(StatusStripSettleOffsetDip(1.0, /*still=*/false), 0.f);
}

TEST(WheelStripModelTest, StackArrivalSnapsToRestInStillMotion) {
  EXPECT_TRUE(motion::DurationFor(motion::Level::kStill, motion::kDurHandoff)
                  .is_zero());
  EXPECT_FLOAT_EQ(StatusStripSettleOffsetDip(0.0, /*still=*/true), 0.f);
  EXPECT_FLOAT_EQ(StatusStripSettleOffsetDip(0.5, /*still=*/true), 0.f);
}

}  // namespace
}  // namespace magican::wheel
