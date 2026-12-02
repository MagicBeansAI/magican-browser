// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SIGNALS_WHATSAPP_CALL_CONTROLLER_H_
#define CHROME_BROWSER_MAGICAN_SIGNALS_WHATSAPP_CALL_CONTROLLER_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/observer_list.h"
#include "base/observer_list_types.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "chrome/browser/magican/signals/whatsapp_ring.h"

namespace magican::signals {

// One bound document: the PageSignalsHost that serves it. Never reused in
// a browser run, so a document that went away never matches a later one.
using DocumentId = uint64_t;
DocumentId NewDocumentId();

// Where a call lives: the document that reported it, and which of that
// document's calls it is (RingMessage::occurrence). Every apply names it, and
// only that document's host passes it on, with the occurrence, to a page
// script that drops it unless that call is still the one it shows.
struct CallTarget {
  DocumentId document = 0;
  int occurrence = 0;
};

// The call offer the infobar shows (background.js:1162-1167).
enum class OfferKind { kIncoming, kOngoing };
struct Offer {
  Offer();
  Offer(const Offer&);
  Offer& operator=(const Offer&);
  ~Offer();

  OfferKind kind = OfferKind::kIncoming;
  std::string caller;
  std::string url;
  std::string title;
  // The call token of the call this offer is for. A choice made on an
  // infobar that showed it acts only while that call is still live.
  std::string token;
};

// How long a Join or Listen waits for Magician to take the call before the
// infobar says it could not (C1 decision on swap-opus-X1-signals-r1 I-1).
inline constexpr base::TimeDelta kWhatsAppApprovalTimeout = base::Seconds(10);

// What the user picked in the call infobar.
enum class RingChoice { kJoin, kListen, kCancel, kIgnore };

// Whether, and why, Magician did not take the user's last Join or Listen.
// kUseObserve: Magician can answer this call only from its Observe panel
// (`refused` with reason "use_observe"). kRefused: any other refusal, a
// timeout, or no control connection.
enum class Refusal { kNone, kRefused, kUseObserve };

// The infobar's controls for an offer (design-P1signals §2, C1 decision 6;
// whatsapp_call_watch.js:264-268): incoming is OK "Join as Magican", extra
// "Listen", Cancel "Cancel", link "Ignore"; ongoing is OK "Listen", Cancel
// "Cancel", link "Ignore". After a kUseObserve refusal, OK opens Magician's
// Observe page instead and there is no Listen (C1 on swap-opus-X1-signals-r2
// I-2): Join and Listen from the infobar would only be refused again.
struct InfoBarLayout {
  // OK opens Magician's Observe page (magican://observe) instead of making
  // a choice; `ok` is then unused.
  bool ok_opens_observe = false;
  RingChoice ok = RingChoice::kJoin;
  std::optional<RingChoice> extra;
  RingChoice cancel = RingChoice::kCancel;
  RingChoice link = RingChoice::kIgnore;
};
InfoBarLayout InfoBarLayoutFor(OfferKind kind,
                               Refusal refusal = Refusal::kNone);

// Magician's Observe page, through the magican:// UI route
// (HandleMagicanURLRewrite maps it to the UI origin's /observe).
inline constexpr char kMagicanObserveUrl[] = "magican://observe";

// The native port of the extension's WhatsApp call state
// (background.js:1033-1202, :1315-1358, :1409-1499, meetable_bot
// a61d33085): the offer, its dismissal, the applied latch and the "poll"
// latch. Magician pushes the ring view (Magican.setWhatsAppRing) instead of
// being polled; pushes are applied only while `polling()` is set, and clear
// it under the poll's stop rule (:1357). UI thread.
//
// Unlike the extension, the browser never answers a call on its own: a Join
// or Listen in the infobar only goes to Magician. The WhatsApp tab is told
// to answer only when Magician's push for the live call says it took the
// call (`approved` or `listening`). That push may answer an infobar choice,
// or an authenticated approval in Magician's Observe panel with no infobar
// choice at all (C1 on swap-opus-X1-signals-r2 I-2); either way it is bound
// to the call's token and document. A `refused` push, no approval within
// kWhatsAppApprovalTimeout of a choice, or a choice no control connection
// took, shows the infobar again with the refusal, and the call keeps
// ringing for the user. Cancel and Ignore act at once, as in the extension.
//
// The call token (C1 decision on swap-codex-P1signals-r2): the browser mints
// an opaque v4 UUID for each (document, occurrence) the first time a page
// reports it ringing or ongoing. It is the `callId` on browser.sock. An
// infobar choice, a page report, a Magician push and every apply act only on
// the live call: the exact token, from the exact document that reported it.
// Anything else is dropped. The token dies when that document reports the
// call ended or cleared, when the document goes away (navigation, reload,
// tab close, discard or renderer crash: OnDocumentGone), when another call
// replaces it, and on a dormancy change. The offer and its infobar go with
// it.
class WhatsAppCallController {
 public:
  // Sends one control event; false when no control connection took it.
  using SendCallback = base::RepeatingCallback<bool(std::string_view method,
                                                    const base::DictValue&)>;

  class Observer : public base::CheckedObserver {
   public:
    // The offer or its dismissal changed: show, replace or hide the
    // infobar (the extension's offer broadcast).
    virtual void OnWhatsAppOfferChanged() {}
    // Tell the page that reported `target` to apply `decision` to that call
    // (applyWhatsAppRingDecision, :1329-1347). Only the tab whose host
    // serves `target.document` acts on it.
    virtual void OnWhatsAppApply(RingApply decision, const CallTarget& target) {
    }
  };

  explicit WhatsAppCallController(SendCallback send);
  WhatsAppCallController(const WhatsAppCallController&) = delete;
  WhatsAppCallController& operator=(const WhatsAppCallController&) = delete;
  ~WhatsAppCallController();

  void AddObserver(Observer* observer);
  void RemoveObserver(Observer* observer);

  // `document`'s ring report, after its host's checks (the
  // whatsapp_call_ring message, :1467-1492): notes the decision, then
  // reports it to Magician. A ring or ongoing report of a (document,
  // occurrence) that is not the live call starts a new one with a new
  // token. Any other report counts only for the live call.
  void OnPageRing(DocumentId document, const RingMessage& message);
  // `document` ignored its call `occurrence` itself (its local:ignore
  // effect, the whatsapp_call_choose {ignore} message).
  void OnPageIgnore(DocumentId document, int occurrence);
  // `document` went away: its host was destroyed. If it had the live call,
  // the call is over for the browser. It is reported to Magician as
  // `ended` (answered or ongoing) or `cleared` (still ringing) with that
  // call's token, so Magician stops anything it started for it, and the
  // infobar goes. A ring that replaces the live call reports the replaced
  // one the same way first.
  void OnDocumentGone(DocumentId document);
  // A choice in the infobar that showed `shown` (:1409-1465), dropped
  // unless `shown.token` is the live call's. Cancel and Ignore apply to the
  // WhatsApp tab at once; Join and Listen wait for Magician (see the class
  // comment).
  void OnChoice(RingChoice choice, const Offer& shown);
  // Magican.setWhatsAppRing: Magician's ring view changed
  // (pollWhatsAppRingOnce, :1349-1358). `call_id` is the token of the call
  // Magician's view is about; a push about another call, or about none
  // (empty), changes nothing. `reason` is the refusal's reason (empty when
  // absent).
  void OnRingPushed(std::string_view phase,
                    std::string_view call_id,
                    std::string_view reason = std::string_view());

  // The extension declares the WhatsApp content script, so the native watch
  // and infobar stand down. Any change starts from empty state.
  void SetDormant(bool dormant);

  bool ShouldShowOffer() const;
  const std::optional<Offer>& offer() const { return offer_; }
  bool dismissed() const { return dismissed_; }
  bool watching() const { return watching_; }
  bool polling() const { return polling_; }
  const std::optional<std::string>& applied() const { return applied_; }
  // A Join or Listen went to Magician, which has not answered yet. The
  // infobar is hidden meanwhile.
  bool awaiting() const { return awaiting_.has_value(); }
  // Magician did not take the last Join or Listen: the infobar shows the
  // refusal until the call or its offer changes, the user chooses again, or
  // Magician answers the call after all.
  bool refused() const { return refusal_ != Refusal::kNone; }
  Refusal refusal() const { return refusal_; }
  // The live call's token, or empty when there is none. A new kind of
  // offer for the same occurrence, the caller's name, a choice (Cancel too:
  // the call stays up until the page reports it gone) or a dismissal keep
  // it.
  std::string_view token() const {
    return call_ ? std::string_view(call_->token) : std::string_view();
  }
  // Where the live call is, if there is one.
  std::optional<CallTarget> target() const;

 private:
  // noteWhatsAppRingDecision (:1153-1202).
  void Note(const RingMessage& message);
  // whatsAppAttendanceMessage (:1141-1151).
  RingMessage AttendanceMessage(const RingMessage& message) const;
  // The live call: where it is and its token.
  struct LiveCall {
    CallTarget target;
    std::string token;
  };

  // Whether `document`'s call `occurrence` is the live call.
  bool IsLive(DocumentId document, int occurrence) const;
  // Sends one Magican.whatsappRing event about the call `token`; false
  // when no control connection accepted it, which counts as a failed post.
  bool Report(const RingMessage& message,
              std::string_view token,
              RingSource source);
  // Ends the live call for the browser because its page went away or
  // another call replaced it: reports `ended` (answered or ongoing) or
  // `cleared` (still ringing) with its own token, and resets. Does not
  // notify.
  void EndLiveCall();
  // Sends `decision` to the live call's document. Nothing without one.
  void Apply(RingApply decision);
  // Sends Join or Listen to Magician's answer: hides the infobar and
  // starts the approval timer.
  void AwaitMagician(RingChoice choice);
  // Magician did not take it (or never got it, or never answered): shows
  // the infobar again with the refusal.
  void Refuse(Refusal refusal);
  void StopAwaiting();
  void NotifyOfferChanged();
  // Ends the live call for the browser: no token, no offer, no wait, no
  // latch. Does not notify.
  void Reset();

  SendCallback send_;
  base::ObserverList<Observer> observers_;
  std::optional<Offer> offer_;
  bool dismissed_ = false;
  bool watching_ = false;
  bool polling_ = false;
  bool dormant_ = false;
  std::optional<std::string> applied_;
  std::optional<LiveCall> call_;
  // The Join or Listen waiting for Magician's answer, for the current call.
  std::optional<RingChoice> awaiting_;
  base::OneShotTimer approval_timer_;
  Refusal refusal_ = Refusal::kNone;
};

}  // namespace magican::signals

#endif  // CHROME_BROWSER_MAGICAN_SIGNALS_WHATSAPP_CALL_CONTROLLER_H_
