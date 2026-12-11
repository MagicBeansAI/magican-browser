// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_strip_model.h"

namespace magican::wheel {
namespace {

constexpr char kGuardMessage[] =
    "Submission guard · Agent stopped at Submit";
constexpr char kYouMessage[] = "You have control";
constexpr char kMagicanMessage[] = "Magican has the wheel";
constexpr char kNeedsYouMessage[] = "Needs you";
constexpr char kWindowInactive[] = "The window is not active";
constexpr char kTabHidden[] = "The tab is not visible";
constexpr char kWaiting[] = "Magican is waiting on you";

bool HasSubmissionId(const WheelStripInput& input) {
  return input.submission_request_id &&
         !input.submission_request_id->empty();
}

}  // namespace

WheelStripDecision DecideWheelStrip(const WheelStripInput& input) {
  WheelStripDecision decision;
  if (!input.wheel_ui_enabled) {
    return decision;
  }
  decision.foreign_control = input.foreign_control;
  decision.visible = input.foreign_control;
  if (!input.provider_installed) {
    return decision;
  }
  const bool guard = HasSubmissionId(input);
  if (!guard && !input.driver) {
    return decision;
  }
  decision.visible = true;
  decision.driver = input.driver;
  if (guard) {
    decision.guard = true;
    decision.message = kGuardMessage;
    return decision;
  }
  switch (*input.driver) {
    case WheelDriver::kMagican:
      decision.message = kMagicanMessage;
      decision.action = WheelStripAction::kTakeOver;
      if (!input.window_active) {
        decision.disabled_reason = kWindowInactive;
      } else if (!input.tab_visible) {
        decision.disabled_reason = kTabHidden;
      } else {
        decision.action_enabled = true;
      }
      break;
    case WheelDriver::kYou:
      decision.message = kYouMessage;
      if (input.user_hold) {
        decision.action = WheelStripAction::kHandBack;
      } else {
        decision.action = WheelStripAction::kResume;
      }
      decision.action_enabled = true;
      break;
    case WheelDriver::kNeedsYou:
      decision.message = kNeedsYouMessage;
      decision.action = WheelStripAction::kTakeOver;
      decision.disabled_reason = kWaiting;
      break;
  }
  return decision;
}

}  // namespace magican::wheel
