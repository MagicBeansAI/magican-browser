// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/assist_tap.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::helpers {
namespace {

base::TimeTicks T(int ms) {
  return base::TimeTicks() + base::Seconds(10) + base::Milliseconds(ms);
}

TEST(AssistTapTest, ShortReleaseSchedulesAndDoesNotStartTheHold) {
  AssistTapRecognizer tap(/*assist_enabled=*/true, /*right_option=*/false);
  EXPECT_EQ(tap.OnOptionDown(T(0)).assist, AssistTapRequest::kNone);
  const AssistTapResult up = tap.OnOptionUp(T(419));
  EXPECT_FALSE(up.voice.has_value());
  EXPECT_EQ(up.assist, AssistTapRequest::kScheduleMenu);
}

TEST(AssistTapTest, HoldAt420StartsVoice) {
  AssistTapRecognizer tap(true, false);
  tap.OnOptionDown(T(0));
  const AssistTapResult hold = tap.OnVoiceHold(T(420));
  ASSERT_TRUE(hold.voice.has_value());
  EXPECT_EQ(*hold.voice, VoiceGesture::kHoldStart);
  EXPECT_EQ(hold.assist, AssistTapRequest::kNone);
}

TEST(AssistTapTest, ReleaseWithin650EndsTheHoldAndSchedules) {
  AssistTapRecognizer tap(true, false);
  tap.OnOptionDown(T(0));
  tap.OnVoiceHold(T(420));
  const AssistTapResult up = tap.OnOptionUp(T(650));
  ASSERT_TRUE(up.voice.has_value());
  EXPECT_EQ(*up.voice, VoiceGesture::kHoldRelease);
  EXPECT_EQ(up.assist, AssistTapRequest::kScheduleMenu);
}

TEST(AssistTapTest, ReleaseAfter650IsVoiceOnly) {
  AssistTapRecognizer tap(true, false);
  tap.OnOptionDown(T(0));
  tap.OnVoiceHold(T(420));
  const AssistTapResult up = tap.OnOptionUp(T(651));
  ASSERT_TRUE(up.voice.has_value());
  EXPECT_EQ(*up.voice, VoiceGesture::kHoldRelease);
  EXPECT_EQ(up.assist, AssistTapRequest::kNone);
}

TEST(AssistTapTest, ForeignCancelsTheHoldAndAPendingOpen) {
  AssistTapRecognizer tap(true, false);
  tap.OnOptionDown(T(0));
  EXPECT_EQ(tap.OnOptionUp(T(50)).assist, AssistTapRequest::kScheduleMenu);
  const AssistTapResult pending = tap.OnForeign(T(80));
  EXPECT_FALSE(pending.voice.has_value());
  EXPECT_EQ(pending.assist, AssistTapRequest::kCancelPending);

  tap.OnOptionDown(T(100));
  const AssistTapResult hold = tap.OnVoiceHold(T(520));
  ASSERT_TRUE(hold.voice.has_value());
  EXPECT_EQ(*hold.voice, VoiceGesture::kHoldStart);
  const AssistTapResult cancelled = tap.OnForeign(T(530));
  ASSERT_TRUE(cancelled.voice.has_value());
  EXPECT_EQ(*cancelled.voice, VoiceGesture::kCancel);
  EXPECT_EQ(cancelled.assist, AssistTapRequest::kNone);
}

TEST(AssistTapTest, NewPressCancelsAHoldThatMissedItsRelease) {
  AssistTapRecognizer tap(true, false);
  tap.OnOptionDown(T(0));
  ASSERT_TRUE(tap.OnVoiceHold(T(420)).voice.has_value());
  const AssistTapResult again = tap.OnOptionDown(T(500));
  ASSERT_TRUE(again.voice.has_value());
  EXPECT_EQ(*again.voice, VoiceGesture::kCancel);
  EXPECT_EQ(again.assist, AssistTapRequest::kNone);
  const AssistTapResult up = tap.OnOptionUp(T(530));
  EXPECT_FALSE(up.voice.has_value());
  EXPECT_EQ(up.assist, AssistTapRequest::kScheduleMenu);
}

TEST(AssistTapTest, NewPressCancelsAPendingOpen) {
  AssistTapRecognizer tap(true, false);
  tap.OnOptionDown(T(0));
  EXPECT_EQ(tap.OnOptionUp(T(40)).assist, AssistTapRequest::kScheduleMenu);
  const AssistTapResult again = tap.OnOptionDown(T(100));
  EXPECT_FALSE(again.voice.has_value());
  EXPECT_EQ(again.assist, AssistTapRequest::kCancelPending);
}

TEST(AssistTapTest, SecondShortReleaseWithin450TogglesComposerVoice) {
  AssistTapRecognizer tap(true, false);
  tap.OnOptionDown(T(0));
  EXPECT_EQ(tap.OnOptionUp(T(40)).assist, AssistTapRequest::kScheduleMenu);
  EXPECT_EQ(tap.OnOptionDown(T(80)).assist, AssistTapRequest::kCancelPending);
  const AssistTapResult second = tap.OnOptionUp(T(40 + 450));
  EXPECT_FALSE(second.voice.has_value());
  EXPECT_EQ(second.assist, AssistTapRequest::kToggleComposerVoice);
}

TEST(AssistTapTest, Release500AfterTheFirstShortTapSchedulesAgain) {
  AssistTapRecognizer tap(true, false);
  tap.OnOptionDown(T(0));
  EXPECT_EQ(tap.OnOptionUp(T(20)).assist, AssistTapRequest::kScheduleMenu);
  EXPECT_EQ(tap.OnOptionDown(T(400)).assist, AssistTapRequest::kCancelPending);
  const AssistTapResult second = tap.OnOptionUp(T(20 + 500));
  EXPECT_FALSE(second.voice.has_value());
  EXPECT_EQ(second.assist, AssistTapRequest::kScheduleMenu);
}

TEST(AssistTapTest, RightOptionDoesNotSchedule) {
  AssistTapRecognizer tap(/*assist_enabled=*/true, /*right_option=*/true);
  tap.OnOptionDown(T(0));
  const AssistTapResult up = tap.OnOptionUp(T(30));
  EXPECT_FALSE(up.voice.has_value());
  EXPECT_EQ(up.assist, AssistTapRequest::kNone);
  tap.OnOptionDown(T(100));
  const AssistTapResult hold = tap.OnVoiceHold(T(520));
  ASSERT_TRUE(hold.voice.has_value());
  EXPECT_EQ(*hold.voice, VoiceGesture::kHoldStart);
  EXPECT_EQ(hold.assist, AssistTapRequest::kNone);
}

TEST(AssistTapTest, AssistDisabledSchedulesNothing) {
  AssistTapRecognizer tap(/*assist_enabled=*/false, /*right_option=*/false);
  tap.OnOptionDown(T(0));
  const AssistTapResult up = tap.OnOptionUp(T(30));
  EXPECT_FALSE(up.voice.has_value());
  EXPECT_EQ(up.assist, AssistTapRequest::kNone);
  tap.OnOptionDown(T(100));
  const AssistTapResult hold = tap.OnVoiceHold(T(520));
  ASSERT_TRUE(hold.voice.has_value());
  EXPECT_EQ(*hold.voice, VoiceGesture::kHoldStart);
  const AssistTapResult release = tap.OnOptionUp(T(600));
  ASSERT_TRUE(release.voice.has_value());
  EXPECT_EQ(*release.voice, VoiceGesture::kHoldRelease);
  EXPECT_EQ(release.assist, AssistTapRequest::kNone);
}

TEST(AssistTapTest, EnableAssistSchedulesTheNextShortRelease) {
  AssistTapRecognizer tap(/*assist_enabled=*/false, /*right_option=*/false);
  tap.OnOptionDown(T(0));
  EXPECT_EQ(tap.OnOptionUp(T(30)).assist, AssistTapRequest::kNone);
  tap.EnableAssist();
  tap.OnOptionDown(T(1000));
  const AssistTapResult up = tap.OnOptionUp(T(1030));
  EXPECT_FALSE(up.voice.has_value());
  EXPECT_EQ(up.assist, AssistTapRequest::kScheduleMenu);
}

TEST(AssistTapTest, EnableAssistLeavesRightOptionVoiceOnly) {
  AssistTapRecognizer tap(/*assist_enabled=*/false, /*right_option=*/true);
  tap.EnableAssist();
  tap.OnOptionDown(T(0));
  const AssistTapResult up = tap.OnOptionUp(T(30));
  EXPECT_FALSE(up.voice.has_value());
  EXPECT_EQ(up.assist, AssistTapRequest::kNone);
  tap.OnOptionDown(T(100));
  const AssistTapResult hold = tap.OnVoiceHold(T(520));
  ASSERT_TRUE(hold.voice.has_value());
  EXPECT_EQ(*hold.voice, VoiceGesture::kHoldStart);
  EXPECT_EQ(hold.assist, AssistTapRequest::kNone);
}

TEST(AssistTapTest, VoiceSuppressionBlocksTheNextSchedule) {
  AssistTapRecognizer tap(true, false);
  tap.OnOptionDown(T(0));
  tap.OnOptionUp(T(10));
  tap.OnOptionDown(T(20));
  EXPECT_EQ(tap.OnOptionUp(T(30)).assist,
            AssistTapRequest::kToggleComposerVoice);
  tap.OnOptionDown(T(40));
  const AssistTapResult blocked = tap.OnOptionUp(T(50));
  EXPECT_EQ(blocked.assist, AssistTapRequest::kNone);
  tap.OnOptionDown(T(30 + 525));
  const AssistTapResult later = tap.OnOptionUp(T(30 + 525 + 20));
  EXPECT_EQ(later.assist, AssistTapRequest::kScheduleMenu);
}

TEST(AssistTapTest, ReleaseAt650WithoutAHoldStillSchedules) {
  AssistTapRecognizer tap(true, false);
  tap.OnOptionDown(T(0));
  const AssistTapResult up = tap.OnOptionUp(T(650));
  EXPECT_FALSE(up.voice.has_value());
  EXPECT_EQ(up.assist, AssistTapRequest::kScheduleMenu);
}

TEST(AssistTapTest, ReleaseAfter650WithoutAHoldDoesNotSchedule) {
  AssistTapRecognizer tap(true, false);
  tap.OnOptionDown(T(0));
  const AssistTapResult up = tap.OnOptionUp(T(651));
  EXPECT_FALSE(up.voice.has_value());
  EXPECT_EQ(up.assist, AssistTapRequest::kNone);
  // 720 is 69 ms after that release. Counting it as a tap would toggle Composer
  // voice.
  tap.OnOptionDown(T(700));
  EXPECT_EQ(tap.OnOptionUp(T(720)).assist, AssistTapRequest::kScheduleMenu);
}

TEST(AssistTapTest, SuppressedTapStillArmsADoubleTapForVoice) {
  AssistTapRecognizer tap(true, false);
  tap.OnOptionDown(T(0));
  tap.OnOptionUp(T(10));
  tap.OnOptionDown(T(20));
  EXPECT_EQ(tap.OnOptionUp(T(30)).assist,
            AssistTapRequest::kToggleComposerVoice);
  tap.OnOptionDown(T(40));
  EXPECT_EQ(tap.OnOptionUp(T(50)).assist, AssistTapRequest::kNone);
  tap.OnOptionDown(T(60));
  EXPECT_EQ(tap.OnOptionUp(T(450)).assist,
            AssistTapRequest::kToggleComposerVoice);
}

TEST(AssistTapTest, HoldReleaseDuringSuppressionDoesNotSchedule) {
  AssistTapRecognizer tap(true, false);
  tap.OnOptionDown(T(0));
  tap.OnOptionUp(T(10));
  tap.OnOptionDown(T(20));
  EXPECT_EQ(tap.OnOptionUp(T(30)).assist,
            AssistTapRequest::kToggleComposerVoice);
  tap.OnOptionDown(T(40));
  tap.OnVoiceHold(T(460));
  const AssistTapResult up = tap.OnOptionUp(T(500));
  ASSERT_TRUE(up.voice.has_value());
  EXPECT_EQ(*up.voice, VoiceGesture::kHoldRelease);
  EXPECT_EQ(up.assist, AssistTapRequest::kNone);
}

TEST(AssistTapTest, OpenedMenuIsNotStillPending) {
  AssistTapRecognizer tap(true, false);
  tap.OnOptionDown(T(0));
  EXPECT_EQ(tap.OnOptionUp(T(40)).assist, AssistTapRequest::kScheduleMenu);
  tap.NoteMenuOpened();
  EXPECT_EQ(tap.OnOptionDown(T(600)).assist, AssistTapRequest::kNone);
}

TEST(AssistTapTest, HoldReleaseIsNotAShortRelease) {
  AssistTapRecognizer tap(true, false);
  tap.OnOptionDown(T(0));
  tap.OnVoiceHold(T(420));
  EXPECT_EQ(tap.OnOptionUp(T(500)).assist, AssistTapRequest::kScheduleMenu);
  tap.OnOptionDown(T(520));
  const AssistTapResult up = tap.OnOptionUp(T(560));
  EXPECT_EQ(up.assist, AssistTapRequest::kScheduleMenu);
}

TEST(AssistMenuSchedulerTest, OpensOnceTheDelayElapses) {
  AssistMenuScheduler menu;
  menu.Arm(T(0));
  EXPECT_FALSE(menu.Tick(T(474)).has_value());
  const std::optional<AssistOpen> open = menu.Tick(T(475));
  ASSERT_TRUE(open.has_value());
  EXPECT_EQ(*open, AssistOpen::kMenu);
  EXPECT_FALSE(menu.armed());
  EXPECT_FALSE(menu.Tick(T(900)).has_value());
}

TEST(AssistMenuSchedulerTest, DisarmDropsTheOpen) {
  AssistMenuScheduler menu;
  menu.Arm(T(0));
  menu.Disarm();
  EXPECT_FALSE(menu.Tick(T(475)).has_value());
}

}  // namespace
}  // namespace magican::helpers
