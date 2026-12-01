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
};

// How long a Join or Listen waits for Magician to take the call before the
// infobar says it could not (C1 decision on swap-opus-X1-signals-r1 I-1).
inline constexpr base::TimeDelta kWhatsAppApprovalTimeout = base::Seconds(10);

// What the user picked in the call infobar.
enum class RingChoice { kJoin, kListen, kCancel, kIgnore };

// The infobar's controls for an offer (design-P1signals §2, C1 decision 6;
// whatsapp_call_watch.js:264-268): incoming is OK "Join as Magican", extra
// "Listen", Cancel "Cancel", link "Ignore"; ongoing is OK "Listen", Cancel
// "Cancel", link "Ignore".
struct InfoBarLayout {
  RingChoice ok = RingChoice::kJoin;
  std::optional<RingChoice> extra;
  RingChoice cancel = RingChoice::kCancel;
  RingChoice link = RingChoice::kIgnore;
};
InfoBarLayout InfoBarLayoutFor(OfferKind kind);

// The native port of the extension's WhatsApp call state
// (background.js:1033-1202, :1315-1358, :1409-1499, meetable_bot
// a61d33085): the offer, its dismissal, the applied latch and the "poll"
// latch. Magician pushes the ring view (Magican.setWhatsAppRing) instead of
// being polled; pushes are applied only while `polling()` is set, and clear
// it under the poll's stop rule (:1357). UI thread.
//
// Unlike the extension, the browser never answers a call on its own: a Join
// or Listen in the infobar only goes to Magician. The WhatsApp tab is told
// to answer only when Magician's push for the same call says it took that
// choice (`approved` for Join, `listening` for Listen). A `refused` push, no
// such push within kWhatsAppApprovalTimeout, or a choice no control
// connection took, shows the infobar again with the refusal, and the call
// keeps ringing for the user. Magician's own approval of a call the user
// made no choice for answers nothing. Cancel and Ignore act at once, as in
// the extension.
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
    // Tell the WhatsApp page to apply `decision` (applyWhatsAppRingDecision,
    // :1329-1347). Only WhatsApp tabs act on it.
    virtual void OnWhatsAppApply(RingApply decision) {}
  };

  explicit WhatsAppCallController(SendCallback send);
  WhatsAppCallController(const WhatsAppCallController&) = delete;
  WhatsAppCallController& operator=(const WhatsAppCallController&) = delete;
  ~WhatsAppCallController();

  void AddObserver(Observer* observer);
  void RemoveObserver(Observer* observer);

  // The page's ring report, after the host's checks (the whatsapp_call_ring
  // message, :1467-1492): notes the decision, then reports it to Magician.
  void OnPageRing(const RingMessage& message);
  // The page ignored the ring itself (its local:ignore effect, the
  // whatsapp_call_choose {ignore} message).
  void OnPageIgnore();
  // A choice in the infobar that showed `shown` (:1409-1465). Cancel and
  // Ignore apply to the WhatsApp tab at once; Join and Listen wait for
  // Magician (see the class comment).
  void OnChoice(RingChoice choice, const Offer& shown);
  // Magican.setWhatsAppRing: Magician's ring view changed
  // (pollWhatsAppRingOnce, :1349-1358). `call_id` is the call_key() of the
  // call Magician's view is about; a push about another call, or about none
  // (empty), changes nothing.
  void OnRingPushed(std::string_view phase, std::string_view call_id);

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
  // refusal (with the same choices) until the call or its offer changes, or
  // the user chooses again.
  bool refused() const { return refused_; }
  // Which call the state is about. It changes when a page reports the call
  // ended or cleared, when a ring is noted after that, and on a dormancy
  // change. A new ring kind, the caller's name, a choice (Cancel too: the
  // call stays up until the page reports it gone) or a dismissal keep it.
  // A decision kept for a page that is still loading goes only to the call
  // it was made for.
  uint64_t call_id() const { return call_id_; }
  // The same call on browser.sock: a fresh v4 UUID whenever call_id()
  // changes, sent as `callId` on every Magican.whatsappRing event. Unique
  // across browser restarts, so a push about a call from before one never
  // matches.
  const std::string& call_key() const { return call_key_; }

 private:
  // noteWhatsAppRingDecision (:1153-1202).
  void Note(const RingMessage& message);
  // whatsAppAttendanceMessage (:1141-1151).
  RingMessage AttendanceMessage(const RingMessage& message) const;
  // Sends one Magican.whatsappRing event about the call `call_key`; false
  // when it was dropped (no control connection), which counts as a failed
  // post.
  bool Report(const RingMessage& message, std::string_view call_key);
  void Apply(RingApply decision);
  // Sends Join or Listen to Magician's answer: hides the infobar and
  // starts the approval timer.
  void AwaitMagician(RingChoice choice);
  // Magician did not take it (or never got it, or never answered): shows
  // the infobar again with the refusal.
  void Refuse();
  void StopAwaiting();
  void NotifyOfferChanged();
  void Reset();
  // The state is now about a new call: bumps call_id_ and call_key_.
  void NextCall();

  SendCallback send_;
  base::ObserverList<Observer> observers_;
  std::optional<Offer> offer_;
  bool dismissed_ = false;
  bool watching_ = false;
  bool polling_ = false;
  bool dormant_ = false;
  std::optional<std::string> applied_;
  uint64_t call_id_ = 0;
  std::string call_key_;
  // A ring was noted and the call has not been reported ended or cleared.
  bool call_open_ = false;
  // The Join or Listen waiting for Magician's answer, for the current call.
  std::optional<RingChoice> awaiting_;
  base::OneShotTimer approval_timer_;
  bool refused_ = false;
};

}  // namespace magican::signals

#endif  // CHROME_BROWSER_MAGICAN_SIGNALS_WHATSAPP_CALL_CONTROLLER_H_
