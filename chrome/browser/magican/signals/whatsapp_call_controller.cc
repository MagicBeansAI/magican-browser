// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/whatsapp_call_controller.h"

#include <utility>

#include "base/logging.h"
#include "base/notreached.h"
#include "base/uuid.h"

namespace magican::signals {

namespace {

std::string_view ChoiceDecision(RingChoice choice) {
  switch (choice) {
    case RingChoice::kJoin:
      return "join";
    case RingChoice::kListen:
      return "listen";
    case RingChoice::kCancel:
      return "cancel";
    case RingChoice::kIgnore:
      return "ignore";
  }
  NOTREACHED();
}

RingApply ChoiceApply(RingChoice choice) {
  switch (choice) {
    case RingChoice::kJoin:
      return RingApply::kJoin;
    case RingChoice::kListen:
      return RingApply::kListen;
    case RingChoice::kCancel:
      return RingApply::kCancel;
    case RingChoice::kIgnore:
      return RingApply::kIgnore;
  }
  NOTREACHED();
}

// The decisions the extension notes before posting (background.js:1472-
// 1478): every RING_DECISIONS value but "profile".
bool IsNotedDecision(std::string_view decision) {
  return IsRingDecision(decision) && decision != "profile";
}

}  // namespace

Offer::Offer() = default;
Offer::Offer(const Offer&) = default;
Offer& Offer::operator=(const Offer&) = default;
Offer::~Offer() = default;

InfoBarLayout InfoBarLayoutFor(OfferKind kind) {
  InfoBarLayout layout;
  if (kind == OfferKind::kOngoing) {
    layout.ok = RingChoice::kListen;
  } else {
    layout.ok = RingChoice::kJoin;
    layout.extra = RingChoice::kListen;
  }
  layout.cancel = RingChoice::kCancel;
  layout.link = RingChoice::kIgnore;
  return layout;
}

WhatsAppCallController::WhatsAppCallController(SendCallback send)
    : send_(std::move(send)),
      call_key_(base::Uuid::GenerateRandomV4().AsLowercaseString()) {}

WhatsAppCallController::~WhatsAppCallController() = default;

void WhatsAppCallController::AddObserver(Observer* observer) {
  observers_.AddObserver(observer);
}

void WhatsAppCallController::RemoveObserver(Observer* observer) {
  observers_.RemoveObserver(observer);
}

bool WhatsAppCallController::ShouldShowOffer() const {
  return !dormant_ && offer_.has_value() && !dismissed_;
}

void WhatsAppCallController::OnPageRing(const RingMessage& message) {
  if (dormant_) {
    return;
  }
  // The banner shows on other tabs even when the report fails (:1468).
  if (IsNotedDecision(message.decision)) {
    Note(message);
  }
  Report(IsAttendanceDecision(message.decision) ? AttendanceMessage(message)
                                                : message);
}

void WhatsAppCallController::OnPageIgnore() {
  if (dormant_) {
    return;
  }
  // :1411-1421: hide everywhere and tell the WhatsApp tab; nothing is
  // reported to Magician.
  dismissed_ = true;
  NotifyOfferChanged();
  Apply(RingApply::kIgnore);
}

void WhatsAppCallController::OnChoice(RingChoice choice, const Offer& shown) {
  if (dormant_) {
    return;
  }
  if (choice == RingChoice::kIgnore) {
    OnPageIgnore();
    return;
  }
  // :1448-1464, with the chosen offer's fields as whatsapp_call_prompt.js
  // sent them (:27-33): report, note the decision if Magician took it, then
  // apply it to the WhatsApp tab either way.
  RingMessage chosen;
  chosen.decision = std::string(ChoiceDecision(choice));
  chosen.url = shown.url;
  chosen.title = shown.title;
  chosen.caller = shown.caller;
  const RingMessage report = AttendanceMessage(chosen);
  if (Report(report)) {
    Note(report);
  }
  Apply(ChoiceApply(choice));
}

void WhatsAppCallController::OnRingPushed(std::string_view phase,
                                          std::string_view call_id) {
  if (dormant_ || !polling_) {
    return;
  }
  // Magician's view of another call (one that ended, or one from before a
  // browser restart), or a push that names no call, never acts on this one.
  if (call_id != call_key_) {
    return;
  }
  const RingPlan plan = PlanRingApply(applied_, phase);
  applied_ = plan.applied;
  if (plan.apply) {
    Apply(*plan.apply);
  }
  if (!plan.keep_polling && !watching_) {
    polling_ = false;
  }
}

void WhatsAppCallController::SetDormant(bool dormant) {
  if (dormant == dormant_) {
    return;
  }
  dormant_ = dormant;
  Reset();
  NotifyOfferChanged();
}

void WhatsAppCallController::Note(const RingMessage& message) {
  const std::string& decision = message.decision;
  if (decision == "incoming" || decision == "ongoing") {
    const OfferKind kind =
        decision == "ongoing" ? OfferKind::kOngoing : OfferKind::kIncoming;
    const bool first = !offer_ || offer_->kind != kind;
    if (!call_open_) {
      NextCall();
      call_open_ = true;
    }
    watching_ = true;
    applied_.reset();
    if (first) {
      dismissed_ = false;
    }
    Offer next;
    next.kind = kind;
    next.caller = !message.caller.empty()
                      ? message.caller
                      : (offer_ ? offer_->caller : std::string());
    next.url = !message.url.empty() ? message.url : kWhatsAppDefaultUrl;
    next.title = message.title;
    offer_ = std::move(next);
  } else if (IsAttendanceDecision(decision)) {
    watching_ = true;
    applied_ = decision == "listen" ? "listen" : "join";
    dismissed_ = true;
  } else if (decision == "cancel") {
    watching_ = false;
    applied_ = "cancel";
    dismissed_ = true;
    offer_.reset();
  } else if (decision == "ignored") {
    watching_ = false;
    applied_ = "ignored";
    dismissed_ = true;
  } else if (decision == "ended" || decision == "cleared") {
    watching_ = false;
    applied_.reset();
    dismissed_ = false;
    offer_.reset();
    NextCall();
    call_open_ = false;
  }
  NotifyOfferChanged();
  // ensureWhatsAppRingPoll (:1315-1321): Magician's pushes apply from now.
  polling_ = true;
}

RingMessage WhatsAppCallController::AttendanceMessage(
    const RingMessage& message) const {
  RingMessage report;
  report.decision = message.decision;
  report.url = !message.url.empty()
                   ? message.url
                   : (offer_ && !offer_->url.empty() ? offer_->url
                                                     : kWhatsAppDefaultUrl);
  report.title = !message.title.empty()
                     ? message.title
                     : (offer_ ? offer_->title : std::string());
  report.caller = !message.caller.empty()
                      ? message.caller
                      : (offer_ ? offer_->caller : std::string());
  report.surface =
      !message.surface.empty()
          ? message.surface
          : (offer_ && offer_->kind == OfferKind::kOngoing ? "ongoing" : "");
  return report;
}

bool WhatsAppCallController::Report(const RingMessage& message) {
  const std::string request_id =
      base::Uuid::GenerateRandomV4().AsLowercaseString();
  if (send_.Run(kWhatsAppRingEvent,
                RingEventParams(message, request_id, call_key_))) {
    return true;
  }
  // A fixed code only: never the caller, title or URL (contract v1 §2).
  LOG(WARNING) << "whatsapp: event dropped, no control connection";
  return false;
}

void WhatsAppCallController::Apply(RingApply decision) {
  for (Observer& observer : observers_) {
    observer.OnWhatsAppApply(decision);
  }
}

void WhatsAppCallController::NotifyOfferChanged() {
  for (Observer& observer : observers_) {
    observer.OnWhatsAppOfferChanged();
  }
}

void WhatsAppCallController::Reset() {
  offer_.reset();
  dismissed_ = false;
  watching_ = false;
  polling_ = false;
  applied_.reset();
  NextCall();
  call_open_ = false;
}

void WhatsAppCallController::NextCall() {
  ++call_id_;
  call_key_ = base::Uuid::GenerateRandomV4().AsLowercaseString();
}

}  // namespace magican::signals
