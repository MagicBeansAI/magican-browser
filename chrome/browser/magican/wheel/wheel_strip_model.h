// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STRIP_MODEL_H_
#define CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STRIP_MODEL_H_

#include <cstdint>
#include <optional>
#include <string>

#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/magican/wheel/wheel_state.h"

namespace magican::wheel {

// Review reveals the handoff in this strip. Open review enters Attention.
enum class WheelStripAction {
  kNone,
  kTakeOver,
  kHandBack,
  kResume,
  kReview,
  kOpenReview,
  kOpenRuns,
};

// Which existing controller call an enabled action makes. A disabled action
// makes none: Take over is not invoked when its preconditions fail.
enum class WheelStripCall {
  kNone,
  kTakeOver,
  kResume,
  kReview,
  kOpenReview,
  kOpenRuns,
};

struct WheelStripTarget {
  automation::TabKey tab;
  uint64_t revision;
  std::string lane;
  std::string execution_id;
  std::optional<std::string> submission_request_id;
  std::optional<std::string> pending_item_id;

  bool operator==(const WheelStripTarget&) const = default;
};

struct WheelStripInput {
  bool wheel_ui_enabled = false;
  bool provider_installed = false;
  bool foreign_control = false;
  std::optional<WheelDriver> driver;
  // Name from the same snapshot. The strip uses it only for the peer
  // detail. Empty keeps the anonymous peer sentence.
  std::string peer_name;
  bool peer_release_available = false;
  PeerTakeoverState peer_takeover_state = PeerTakeoverState::kNone;
  bool tutor = false;
  bool user_hold = false;
  bool window_active = false;
  bool tab_visible = false;
  bool control_connected = false;
  bool resume_available = false;
  bool resume_pending = false;
  bool sign_in_handoff = false;
  bool review_available = false;
  bool runs_item_available = false;
  bool review_revealed = false;
  // Set only when the current lane status carries a submission request id.
  // needs_user and browser_handoff do not set this.
  std::optional<std::string> submission_request_id;
};

struct WheelStripDecision {
  bool visible = false;
  bool guard = false;
  bool foreign_control = false;
  std::optional<WheelDriver> driver;
  WheelStripAction action = WheelStripAction::kNone;
  bool action_enabled = false;
  std::string disabled_reason;
  std::string message;
  // The second line under the title. Empty when this state has one line.
  std::string detail;
};

// Phase 3 enables the strip. Foreign control is an independent notice.
// The provider is required for Wheel and submission guard controls.
WheelStripDecision DecideWheelStrip(const WheelStripInput& input);

enum class WheelEarCapture {
  kPageActivity,
  kDisclosure,
  kRecordingAudio,
  kPausedAudio,
};

// Chromium still shows its sharing indicators. This band gives the Ear
// disclosure and exact recorder controls priority over generic sharing copy.
inline bool ShowsBrowserSharing(bool live_media_capture,
                                bool current_ear,
                                WheelEarCapture ear) {
  return live_media_capture &&
         (!current_ear || ear == WheelEarCapture::kPageActivity);
}

// A visible Wheel row arriving at needs-you settles once even when its row
// count does not change. Newly visible rows use the ordinary row arrival.
inline bool ExistingWheelRowEntersNeedsYou(bool was_visible,
                                          bool is_visible,
                                          bool was_needs_you,
                                          bool is_needs_you) {
  return was_visible && is_visible && !was_needs_you && is_needs_you;
}

inline WheelStripCall CallFor(const WheelStripDecision& decision) {
  if (!decision.action_enabled) {
    return WheelStripCall::kNone;
  }
  switch (decision.action) {
    case WheelStripAction::kTakeOver:
      return WheelStripCall::kTakeOver;
    case WheelStripAction::kHandBack:
    case WheelStripAction::kResume:
      return WheelStripCall::kResume;
    case WheelStripAction::kReview:
      return WheelStripCall::kReview;
    case WheelStripAction::kOpenReview:
      return WheelStripCall::kOpenReview;
    case WheelStripAction::kOpenRuns:
      return WheelStripCall::kOpenRuns;
    case WheelStripAction::kNone:
      return WheelStripCall::kNone;
  }
}

// Wheel and Capture share one row height. A hidden band adds nothing.
// The arrival distance is motion on the stack. It is not extra page height.
inline constexpr int kStatusStripRowDip = 42;
inline constexpr int kStatusStripArrivalDip = 8;

inline int StatusStripStackHeight(bool wheel_band, bool capture_band) {
  const int bands =
      static_cast<int>(wheel_band) + static_cast<int>(capture_band);
  return bands * kStatusStripRowDip;
}

// Vertical offset of the stack during the arrival handoff. It starts 8 DIP
// above rest and eases to 0 without overshoot; Still lands at 0 immediately.
// Preferred page height never reads this value.
inline float StatusStripSettleOffsetDip(double clock_progress, bool still) {
  if (still || clock_progress >= 1.0) {
    return 0.f;
  }
  if (clock_progress <= 0.0) {
    return -static_cast<float>(kStatusStripArrivalDip);
  }
  return static_cast<float>(-kStatusStripArrivalDip) *
         static_cast<float>(1.0 - motion::EaseSettle(clock_progress));
}

}  // namespace magican::wheel

#endif  // CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STRIP_MODEL_H_
