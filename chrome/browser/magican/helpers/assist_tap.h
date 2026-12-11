// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_TAP_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_TAP_H_

#include <atomic>
#include <optional>

#include "base/time/time.h"
#include "chrome/browser/magican/helpers/voice_broker.h"

namespace magican::helpers {

// Desktop's combined Option gesture, on one tap. The 420 ms voice hold is
// the caller's timer. This object classifies the edges.
inline constexpr base::TimeDelta kAssistVoiceHold = base::Milliseconds(420);
inline constexpr base::TimeDelta kAssistVoiceOnlyAfter =
    base::Milliseconds(650);
inline constexpr base::TimeDelta kAssistMenuDelay = base::Milliseconds(475);
inline constexpr base::TimeDelta kAssistDoubleTapWindow =
    base::Milliseconds(450);
inline constexpr base::TimeDelta kAssistVoiceSuppressionSlack =
    base::Milliseconds(50);
inline constexpr base::TimeDelta kAssistVoiceSuppression =
    kAssistMenuDelay + kAssistVoiceSuppressionSlack;

enum class AssistTapRequest {
  kNone,
  kScheduleMenu,
  kCancelPending,
  kToggleComposerVoice,
};

enum class AssistOpen { kMenu, kComposerVoice };

struct AssistTapResult {
  std::optional<VoiceGesture> voice;
  AssistTapRequest assist = AssistTapRequest::kNone;
};

// `assist_enabled` is false until this process owns the host gateway.
// Right Option stays voice-only either way.
class AssistTapRecognizer {
 public:
  AssistTapRecognizer(bool assist_enabled, bool right_option);

  // One way. A right-Option recognizer stays voice-only.
  void EnableAssist();

  AssistTapResult OnForeign(base::TimeTicks now);
  AssistTapResult OnOptionDown(base::TimeTicks now);
  AssistTapResult OnOptionUp(base::TimeTicks now);
  AssistTapResult OnVoiceHold(base::TimeTicks now);
  // The 475 ms menu timer fired. The open is no longer pending.
  void NoteMenuOpened();

 private:
  std::atomic<bool> assist_enabled_;
  const bool right_option_;
  bool down_ = false;
  bool engaged_ = false;
  bool menu_pending_ = false;
  base::TimeTicks down_at_;
  base::TimeTicks suppress_until_;
  std::optional<base::TimeTicks> last_short_release_;
};

// The 475 ms wait between a schedule request and the menu open.
class AssistMenuScheduler {
 public:
  void Arm(base::TimeTicks now);
  void Disarm();
  bool armed() const { return armed_; }
  // kMenu once `now` has reached the arm deadline. One shot.
  std::optional<AssistOpen> Tick(base::TimeTicks now);

 private:
  bool armed_ = false;
  base::TimeTicks deadline_;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_TAP_H_
