// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STRIP_MODEL_H_
#define CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STRIP_MODEL_H_

#include <optional>
#include <string>

#include "chrome/browser/magican/wheel/wheel_state.h"

namespace magican::wheel {

// What the status.wheel strip offers. Take over, Hand back, and Resume are
// the only actions. The strip does not release a hold itself.
enum class WheelStripAction { kNone, kTakeOver, kHandBack, kResume };

// Which existing controller call an enabled action makes. A disabled action
// makes none: Take over is not invoked when its preconditions fail.
enum class WheelStripCall { kNone, kTakeOver, kResume };

struct WheelStripInput {
  bool wheel_ui_enabled = false;
  bool provider_installed = false;
  bool foreign_control = false;
  std::optional<WheelDriver> driver;
  bool user_hold = false;
  bool window_active = false;
  bool tab_visible = false;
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
};

// Phase 3 enables the strip. Foreign control is an independent notice.
// The provider is required for Wheel and submission guard controls.
WheelStripDecision DecideWheelStrip(const WheelStripInput& input);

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
    case WheelStripAction::kNone:
      return WheelStripCall::kNone;
  }
}

}  // namespace magican::wheel

#endif  // CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STRIP_MODEL_H_
