// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_strip_model.h"

namespace magican::wheel {
namespace {

constexpr char kGuardMessage[] =
    "Submission guard · Agent stopped at Submit";
constexpr char kYouMessage[] = "You hold the wheel.";
constexpr char kYouDetail[] = "What you type stays out of the tape.";
constexpr char kNobodyHolds[] = "Nobody holds the wheel.";
constexpr char kNobodyIsDriving[] = "Nobody is driving this tab.";
constexpr char kMagicanMessage[] = "Magican has the wheel";
constexpr char kTutorMessage[] = "Tutor has the wheel";
constexpr char kPeerMessage[] = "A peer has the wheel";
constexpr char kPeerDetail[] = "Another device or person drives this tab.";
constexpr char kPeerHolds[] = "The peer still holds the wheel";
constexpr char kPeerReleasePending[] = "Waiting for the peer to release control";
constexpr char kPeerReleaseUncertain[] = "Peer release is not yet confirmed";
constexpr char kPeerReleaseRefused[] = "The peer refused takeover";
constexpr char kPeerReleaseDisconnected[] = "Peer release connection was interrupted";
constexpr char kPeerReleaseStale[] = "The peer grant changed; refresh before takeover";
constexpr char kNeedsYouMessage[] = "Needs you";
constexpr char kWindowInactive[] = "The window is not active";
constexpr char kTabHidden[] = "The tab is not visible";
constexpr char kWaiting[] = "Magican is waiting on you";
constexpr char kSignIn[] = "Magican paused for a sign-in.";
constexpr char kSignInDetail[] =
    "Nobody holds the wheel. Sign in here, then confirm in Attention.";
constexpr char kDisconnected[] = "Waiting for Magician to reconnect";
constexpr char kHandingBack[] = "Handing back to Magican…";
constexpr char kUnavailable[] = "The run cannot be resumed here";
constexpr char kReviewUnavailable[] = "This submission cannot be opened here";

std::string InactiveReason(const WheelStripInput& input) {
  if (!input.window_active) {
    return kWindowInactive;
  }
  if (!input.tab_visible) {
    return kTabHidden;
  }
  return {};
}

bool HasSubmissionId(const WheelStripInput& input) {
  return input.submission_request_id &&
         !input.submission_request_id->empty();
}

void SetOpenRunsAction(const WheelStripInput& input,
                       WheelStripDecision& decision) {
  decision.action = WheelStripAction::kOpenRuns;
  decision.disabled_reason = InactiveReason(input);
  if (decision.disabled_reason.empty() && !input.control_connected) {
    decision.disabled_reason = kDisconnected;
  }
  decision.action_enabled = decision.disabled_reason.empty();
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
    decision.action = input.review_revealed ? WheelStripAction::kOpenReview
                                            : WheelStripAction::kReview;
    if (input.review_revealed) {
      decision.detail = "The tab stays paused while you review in Attention.";
    }
    decision.disabled_reason = InactiveReason(input);
    if (decision.disabled_reason.empty() && !input.control_connected) {
      decision.disabled_reason = kDisconnected;
    } else if (decision.disabled_reason.empty() && !input.review_available) {
      decision.disabled_reason = kReviewUnavailable;
    }
    decision.action_enabled = decision.disabled_reason.empty();
    return decision;
  }
  switch (*input.driver) {
    case WheelDriver::kMagican:
      decision.message = input.tutor ? kTutorMessage : kMagicanMessage;
      decision.action = WheelStripAction::kTakeOver;
      decision.disabled_reason = InactiveReason(input);
      decision.action_enabled = decision.disabled_reason.empty();
      break;
    case WheelDriver::kYou:
      decision.message = kYouMessage;
      if (input.sign_in_handoff) {
        decision.detail = "Sign in here, then confirm in Attention.";
        if (input.runs_item_available) {
          SetOpenRunsAction(input, decision);
        }
        break;
      }
      decision.detail = kYouDetail;
      if (input.user_hold) {
        decision.action = WheelStripAction::kHandBack;
      } else {
        decision.action = WheelStripAction::kResume;
      }
      decision.disabled_reason = InactiveReason(input);
      if (input.resume_pending && input.control_connected) {
        decision.message = kHandingBack;
        decision.detail.clear();
      }
      if (decision.disabled_reason.empty()) {
        if (!input.control_connected) {
          decision.disabled_reason = kDisconnected;
        } else if (input.resume_pending) {
          decision.disabled_reason = kHandingBack;
        } else if (!input.resume_available) {
          decision.disabled_reason = kUnavailable;
        }
      }
      decision.action_enabled = decision.disabled_reason.empty();
      break;
    case WheelDriver::kNeedsYou:
      decision.message = input.sign_in_handoff ? kSignIn : kNeedsYouMessage;
      if (input.sign_in_handoff) {
        decision.detail = kSignInDetail;
      }
      if (input.runs_item_available) {
        decision.detail = kNobodyIsDriving;
        SetOpenRunsAction(input, decision);
      } else if (!input.sign_in_handoff) {
        decision.action = WheelStripAction::kTakeOver;
        decision.disabled_reason = kWaiting;
      }
      break;
    case WheelDriver::kPeer:
      // One authority per tab: the peer holds the wheel. Taking it back
      // needs retiring the peer through its admitted authority, which no
      // surface can do yet — the action stays visible but unavailable
      // rather than promising what the handler cannot complete.
      decision.message = kPeerMessage;
      decision.detail =
          input.peer_name.empty() ? kPeerDetail : input.peer_name;
      decision.action = WheelStripAction::kTakeOver;
      switch (input.peer_takeover_state) {
        case PeerTakeoverState::kPending:
          decision.message = kPeerReleasePending;
          decision.detail = "The peer keeps control until its exact grant is released.";
          decision.disabled_reason = kPeerReleasePending;
          break;
        case PeerTakeoverState::kUncertain:
          decision.message = kPeerReleaseUncertain;
          decision.detail = "Retry the same request; the peer keeps control until release is confirmed.";
          decision.disabled_reason = input.peer_release_available
                                         ? std::string()
                                         : kPeerReleaseUncertain;
          break;
        case PeerTakeoverState::kRefused:
          decision.message = kPeerReleaseRefused;
          decision.disabled_reason = input.peer_release_available
                                         ? std::string()
                                         : kPeerHolds;
          break;
        case PeerTakeoverState::kDisconnected:
          decision.message = kPeerReleaseDisconnected;
          decision.disabled_reason = input.control_connected &&
                                             input.peer_release_available
                                         ? std::string()
                                         : kDisconnected;
          break;
        case PeerTakeoverState::kStale:
          decision.message = kPeerReleaseStale;
          decision.disabled_reason = kPeerHolds;
          break;
        case PeerTakeoverState::kNone:
          decision.disabled_reason = input.peer_release_available
                                         ? std::string()
                                         : kPeerHolds;
          break;
      }
      if (decision.disabled_reason.empty()) {
        decision.disabled_reason = InactiveReason(input);
      }
      if (decision.disabled_reason.empty() && !input.control_connected) {
        decision.disabled_reason = kDisconnected;
      }
      decision.action_enabled = decision.disabled_reason.empty();
      break;
  }
  return decision;
}

}  // namespace magican::wheel
