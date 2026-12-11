// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/assist_tap.h"

#include <utility>

namespace magican::helpers {

AssistTapRecognizer::AssistTapRecognizer(bool assist_enabled,
                                         bool right_option)
    : assist_enabled_(assist_enabled && !right_option),
      right_option_(right_option) {}

void AssistTapRecognizer::EnableAssist() {
  if (!right_option_) {
    assist_enabled_.store(true);
  }
}

AssistTapResult AssistTapRecognizer::OnForeign(base::TimeTicks /*now*/) {
  AssistTapResult result;
  down_ = false;
  if (std::exchange(engaged_, false)) {
    result.voice = VoiceGesture::kCancel;
  }
  last_short_release_.reset();
  if (std::exchange(menu_pending_, false)) {
    result.assist = AssistTapRequest::kCancelPending;
  }
  return result;
}

AssistTapResult AssistTapRecognizer::OnOptionDown(base::TimeTicks now) {
  AssistTapResult result;
  // A new press cancels a pending menu before this release is classified.
  // A hold that never saw its release is cancelled too. The double-tap
  // window stays, so this down can still start Composer voice.
  if (std::exchange(engaged_, false)) {
    result.voice = VoiceGesture::kCancel;
  }
  if (std::exchange(menu_pending_, false)) {
    result.assist = AssistTapRequest::kCancelPending;
  }
  down_ = true;
  down_at_ = now;
  return result;
}

AssistTapResult AssistTapRecognizer::OnOptionUp(base::TimeTicks now) {
  AssistTapResult result;
  if (!down_) {
    return result;
  }
  const base::TimeDelta duration = now - down_at_;
  down_ = false;
  if (engaged_) {
    engaged_ = false;
    result.voice = VoiceGesture::kHoldRelease;
    // A hold release is not a short release. One still down at 650 ms does
    // not schedule on the way up.
    if (assist_enabled_.load() && duration <= kAssistVoiceOnlyAfter &&
        now >= suppress_until_) {
      menu_pending_ = true;
      result.assist = AssistTapRequest::kScheduleMenu;
    }
    return result;
  }
  if (!assist_enabled_.load()) {
    return result;
  }
  // The 420 ms hold did not fire. Desktop still treats a press longer than
  // 650 ms as voice-only, so this release neither schedules nor counts as a
  // tap.
  if (duration > kAssistVoiceOnlyAfter) {
    last_short_release_.reset();
    return result;
  }
  // Suppression blocks the menu only. Composer voice still answers a second
  // tap, which is why the double-tap check comes first.
  if (last_short_release_ &&
      now - *last_short_release_ <= kAssistDoubleTapWindow) {
    last_short_release_.reset();
    menu_pending_ = false;
    suppress_until_ = now + kAssistVoiceSuppression;
    result.assist = AssistTapRequest::kToggleComposerVoice;
    return result;
  }
  last_short_release_ = now;
  if (now >= suppress_until_) {
    menu_pending_ = true;
    result.assist = AssistTapRequest::kScheduleMenu;
  }
  return result;
}

void AssistTapRecognizer::NoteMenuOpened() {
  menu_pending_ = false;
}

AssistTapResult AssistTapRecognizer::OnVoiceHold(base::TimeTicks /*now*/) {
  AssistTapResult result;
  if (down_ && !engaged_) {
    engaged_ = true;
    last_short_release_.reset();
    result.voice = VoiceGesture::kHoldStart;
  }
  return result;
}

void AssistMenuScheduler::Arm(base::TimeTicks now) {
  armed_ = true;
  deadline_ = now + kAssistMenuDelay;
}

void AssistMenuScheduler::Disarm() {
  armed_ = false;
}

std::optional<AssistOpen> AssistMenuScheduler::Tick(base::TimeTicks now) {
  if (!armed_ || now < deadline_) {
    return std::nullopt;
  }
  armed_ = false;
  return AssistOpen::kMenu;
}

}  // namespace magican::helpers
