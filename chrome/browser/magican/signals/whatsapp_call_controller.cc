// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/whatsapp_call_controller.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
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

// The decisions the extension notes before posting (background.js:1472-
// 1478): every RING_DECISIONS value but "profile".
bool IsNotedDecision(std::string_view decision) {
  return IsRingDecision(decision) && decision != "profile";
}

// A report that a call is ringing or up: the only kind that can start one.
bool IsRingReport(std::string_view decision) {
  return decision == "incoming" || decision == "ongoing";
}

}  // namespace

DocumentId NewDocumentId() {
  // UI thread only, as every caller (PageSignalsHost) is.
  static DocumentId last = 0;
  return ++last;
}

Offer::Offer() = default;
Offer::Offer(const Offer&) = default;
Offer& Offer::operator=(const Offer&) = default;
Offer::~Offer() = default;

InfoBarLayout InfoBarLayoutFor(OfferKind kind, Refusal refusal) {
  InfoBarLayout layout;
  if (refusal == Refusal::kUseObserve) {
    layout.ok_opens_observe = true;
  } else if (kind == OfferKind::kOngoing) {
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
    : send_(std::move(send)) {}

WhatsAppCallController::~WhatsAppCallController() = default;

void WhatsAppCallController::AddObserver(Observer* observer) {
  observers_.AddObserver(observer);
}

void WhatsAppCallController::RemoveObserver(Observer* observer) {
  observers_.RemoveObserver(observer);
}

bool WhatsAppCallController::ShouldShowOffer() const {
  return !dormant_ && call_.has_value() && offer_.has_value() && !dismissed_;
}

std::optional<CallTarget> WhatsAppCallController::target() const {
  if (!call_) {
    return std::nullopt;
  }
  return call_->target;
}

bool WhatsAppCallController::IsLive(DocumentId document,
                                    int occurrence) const {
  return call_ && call_->target.document == document &&
         call_->target.occurrence == occurrence;
}

void WhatsAppCallController::OnPageRing(DocumentId document,
                                        const RingMessage& message) {
  if (dormant_) {
    return;
  }
  if (!IsLive(document, message.occurrence)) {
    if (!IsRingReport(message.decision)) {
      // About a call that is no longer live, or another document's: the
      // browser has nothing to note or report for it.
      return;
    }
    // A new call, or a call first seen in this document: whatever was live
    // is over for the browser, and so is anything bound to its token.
    // Magician hears that with the old call's own token first, so a session
    // it runs for that call stops even though the page will not report it
    // again (a second call in the same tab; C1 on swap-opus-X1-signals-r2).
    if (call_) {
      EndLiveCall();
    } else {
      Reset();
    }
    call_ = LiveCall{CallTarget{document, message.occurrence},
                     base::Uuid::GenerateRandomV4().AsLowercaseString()};
  }
  // Note() may end the call; the report is still about it.
  const std::string token = call_->token;
  // The banner shows on other tabs even when the report fails (:1468).
  if (IsNotedDecision(message.decision)) {
    Note(message);
  }
  Report(IsAttendanceDecision(message.decision) ? AttendanceMessage(message)
                                                : message,
         token, RingSource::kPage);
}

void WhatsAppCallController::OnPageIgnore(DocumentId document,
                                          int occurrence) {
  if (dormant_ || !IsLive(document, occurrence)) {
    return;
  }
  // :1411-1421: hide everywhere and tell the WhatsApp tab; nothing is
  // reported to Magician. A Join or Listen still waiting is dropped, so its
  // timeout does not bring the infobar back.
  StopAwaiting();
  refusal_ = Refusal::kNone;
  dismissed_ = true;
  NotifyOfferChanged();
  Apply(RingApply::kIgnore);
}

void WhatsAppCallController::OnDocumentGone(DocumentId document) {
  if (dormant_ || !call_ || call_->target.document != document) {
    return;
  }
  // The call's page is gone (navigation, reload, tab close, discard or a
  // renderer crash), and the call with it: WhatsApp Web ran it there.
  EndLiveCall();
  NotifyOfferChanged();
}

void WhatsAppCallController::EndLiveCall() {
  if (!call_) {
    return;
  }
  RingMessage gone;
  const bool answered =
      (applied_ && (*applied_ == "join" || *applied_ == "listen")) ||
      (offer_ && offer_->kind == OfferKind::kOngoing);
  gone.decision = answered ? "ended" : "cleared";
  const std::string token = call_->token;
  const RingMessage report = AttendanceMessage(gone);
  Reset();
  Report(report, token, RingSource::kPage);
}

void WhatsAppCallController::OnChoice(RingChoice choice, const Offer& shown) {
  // Only a choice made on the live call's own offer: a click queued while
  // that call ended and another rang must not act on the new one.
  if (dormant_ || !call_ || shown.token != call_->token) {
    return;
  }
  if (choice == RingChoice::kIgnore) {
    OnPageIgnore(call_->target.document, call_->target.occurrence);
    return;
  }
  // :1448-1464, with the chosen offer's fields as whatsapp_call_prompt.js
  // sent them (:27-33).
  RingMessage chosen;
  chosen.decision = std::string(ChoiceDecision(choice));
  chosen.url = shown.url;
  chosen.title = shown.title;
  chosen.caller = shown.caller;
  const RingMessage report = AttendanceMessage(chosen);
  if (choice == RingChoice::kCancel) {
    // Report, note it if Magician took it, and hang up either way.
    if (Report(report, call_->token, RingSource::kChoice)) {
      Note(report);
    }
    Apply(RingApply::kCancel);
    return;
  }
  // Join or Listen. The extension clicked Accept here whatever Magician did,
  // which answered the call on the user's own microphone whenever Magician
  // refused (swap-opus-X1-signals-r1 I-1). Now only Magician's approval
  // answers it (OnRingPushed).
  if (!Report(report, call_->token, RingSource::kChoice)) {
    // No control connection took it, so no approval can come.
    Refuse(Refusal::kRefused);
    return;
  }
  AwaitMagician(choice);
}

void WhatsAppCallController::OnRingPushed(std::string_view phase,
                                          std::string_view call_id,
                                          std::string_view reason) {
  if (dormant_ || !polling_) {
    return;
  }
  // Magician's view of another call (one that ended, one in a document that
  // went away, or one from before a browser restart), or a push that names
  // no call, never acts on the live one.
  if (!call_ || call_id != call_->token) {
    return;
  }
  if (phase == kRingPhaseRefused) {
    // Answers a waiting choice, or corrects a refusal already shown (the
    // deadline passed before Magician's answer arrived), so the infobar
    // says what the user can do. With neither, there is nothing to answer.
    if (awaiting_ || refusal_ != Refusal::kNone) {
      Refuse(reason == kRefusalReasonUseObserve ? Refusal::kUseObserve
                                                : Refusal::kRefused);
    }
    return;
  }
  const RingPlan plan = PlanRingApply(applied_, phase);
  if (plan.apply == RingApply::kJoin || plan.apply == RingApply::kListen) {
    // Magician took this call: its session is live (it pushes `starting`
    // until then). That answers an infobar choice, or an approval made in
    // Magician's Observe panel with no infobar choice, including after the
    // infobar showed a refusal (C1 on swap-opus-X1-signals-r2 I-2). The
    // token check above binds it to this call and its document. A waiting
    // choice and any refusal end here, and the offer hides as it did when
    // the extension noted a join.
    StopAwaiting();
    refusal_ = Refusal::kNone;
    dismissed_ = true;
    NotifyOfferChanged();
  }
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
    watching_ = true;
    applied_.reset();
    if (first) {
      // A new offer: a choice made for the previous one, or its refusal,
      // is about an offer that is gone.
      StopAwaiting();
      refusal_ = Refusal::kNone;
      dismissed_ = false;
    }
    Offer next;
    next.kind = kind;
    next.caller = !message.caller.empty()
                      ? message.caller
                      : (offer_ ? offer_->caller : std::string());
    next.url = !message.url.empty() ? message.url : kWhatsAppDefaultUrl;
    next.title = message.title;
    next.token = call_ ? call_->token : std::string();
    offer_ = std::move(next);
  } else if (IsAttendanceDecision(decision)) {
    watching_ = true;
    applied_ = decision == "listen" ? "listen" : "join";
    dismissed_ = true;
  } else if (decision == "cancel") {
    StopAwaiting();
    refusal_ = Refusal::kNone;
    watching_ = false;
    applied_ = "cancel";
    dismissed_ = true;
    offer_.reset();
  } else if (decision == "ignored") {
    StopAwaiting();
    refusal_ = Refusal::kNone;
    watching_ = false;
    applied_ = "ignored";
    dismissed_ = true;
  } else if (decision == "ended" || decision == "cleared") {
    StopAwaiting();
    refusal_ = Refusal::kNone;
    watching_ = false;
    applied_.reset();
    dismissed_ = false;
    offer_.reset();
    // The token dies with the call; the next ring mints another.
    call_.reset();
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

bool WhatsAppCallController::Report(const RingMessage& message,
                                    std::string_view token,
                                    RingSource source) {
  const std::string request_id =
      base::Uuid::GenerateRandomV4().AsLowercaseString();
  if (send_.Run(kWhatsAppRingEvent,
                RingEventParams(message, request_id, token, source))) {
    return true;
  }
  // A fixed code only: never the caller, title or URL (contract v1 §2).
  LOG(WARNING) << "whatsapp: event dropped, no control connection took it";
  return false;
}

void WhatsAppCallController::AwaitMagician(RingChoice choice) {
  // As noteWhatsAppRingDecision for join or listen (:1180-1185), except
  // that nothing is applied yet, so the latch stays clear for Magician's
  // approval to apply.
  watching_ = true;
  applied_.reset();
  dismissed_ = true;
  refusal_ = Refusal::kNone;
  awaiting_ = choice;
  approval_timer_.Start(FROM_HERE, kWhatsAppApprovalTimeout,
                        base::BindOnce(&WhatsAppCallController::Refuse,
                                       base::Unretained(this),
                                       Refusal::kRefused));
  NotifyOfferChanged();
  polling_ = true;
}

void WhatsAppCallController::Refuse(Refusal refusal) {
  StopAwaiting();
  refusal_ = refusal;
  // The offer comes back on every tab with the refusal, so the user can
  // answer the still-ringing call, cancel or ignore it, or try again.
  dismissed_ = false;
  NotifyOfferChanged();
}

void WhatsAppCallController::StopAwaiting() {
  awaiting_.reset();
  approval_timer_.Stop();
}

void WhatsAppCallController::Apply(RingApply decision) {
  if (!call_) {
    return;
  }
  const CallTarget target = call_->target;
  for (Observer& observer : observers_) {
    observer.OnWhatsAppApply(decision, target);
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
  call_.reset();
  StopAwaiting();
  refusal_ = Refusal::kNone;
}

}  // namespace magican::signals
