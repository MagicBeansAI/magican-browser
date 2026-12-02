// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SIGNALS_WHATSAPP_RING_H_
#define CHROME_BROWSER_MAGICAN_SIGNALS_WHATSAPP_RING_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/values.h"

// Ports of magicutor/extension/whatsapp_call_ring.mjs (meetable_bot
// a61d33085): the ring report's caps and the ring-view apply plan. No
// //content deps, so unit tests build without a browser.
namespace magican::signals {

// Contract browser.sock v1 §14 events.
inline constexpr char kAmbientSignalsBatchEvent[] =
    "Magican.ambientSignalsBatch";
inline constexpr char kWhatsAppRingEvent[] = "Magican.whatsappRing";

// The only origin whose page may report a ring (ring.mjs:48-53).
inline constexpr char kWhatsAppOrigin[] = "https://web.whatsapp.com";
inline constexpr char kWhatsAppDefaultUrl[] = "https://web.whatsapp.com/";
// Title and caller are cut to this many UTF-16 units (ring.mjs:63-69).
inline constexpr size_t kRingTextLimit = 180;

// One ring report from whatsapp_call_page.js (`notify`, :19-32), or one the
// browser builds for a choice in the call infobar (background.js:1141-1151).
struct RingMessage {
  RingMessage();
  RingMessage(const RingMessage&);
  RingMessage& operator=(const RingMessage&);
  ~RingMessage();

  std::string decision;
  std::string url;
  std::string title;
  std::string caller;
  // "ongoing" when the report came from an ongoing call, else empty.
  std::string surface;
  // Which call in the reporting document the report is about: the page
  // script's count of the calls it has seen, from 1. Never sent to
  // Magician; the browser maps (document, occurrence) to the call token.
  // 0 on reports the browser builds for an infobar choice.
  int occurrence = 0;
};

// RING_DECISIONS (ring.mjs:8-19).
bool IsRingDecision(std::string_view decision);
// Join, approved and listen: the decisions that may start Magician's voice
// side (ring.mjs:146-149, background.js:1470).
bool IsAttendanceDecision(std::string_view decision);

// The page's report with whatsAppRingPayload's rules (ring.mjs:55-74):
// nullopt unless `decision` is a RING_DECISIONS string and `occurrence` an
// integer of at least 1; the URL kept only when it is WhatsApp Web's; title
// and caller with whitespace runs collapsed, trimmed and cut to 180.
// `surface` is kept only as "ongoing".
std::optional<RingMessage> RingMessageFromPage(const base::DictValue& report);

// Who a Magican.whatsappRing event speaks for (contract §14.1 `source`):
// the WhatsApp page's own watcher, or the user's choice in the call
// infobar. Magician opens its voice gate only on a `page` join or listen
// for the call (swap-opus-X1-signals-r2 I-1). The `ended`/`cleared` the
// browser reports for a call whose page went away, or that another call
// replaced, are about the page's call and go as `page`.
enum class RingSource { kPage, kChoice };

// The Magican.whatsappRing params for `message` (contract §14):
// {requestId, callId, source, decision, url, title, caller?, surface?}.
// `callId` is the call token of the call the report is about, which
// Magician echoes on its setWhatsAppRing pushes. `occurrence` is never
// sent. `caller` only when non-empty, as the
// payload did; `surface` only for an attendance decision from an ongoing
// call, which Magician's Join/Listen prelude reads (ring.mjs:155-157). The
// browser never sends `profile`: no page or choice carries one.
base::DictValue RingEventParams(const RingMessage& message,
                                std::string_view request_id,
                                std::string_view call_id,
                                RingSource source);

// The Magican.setWhatsAppRing phase Magician sends once, with the event's
// callId, when it does not take a Join or Listen (contract §14.2). Not a
// phase of Magician's ring view; PlanRingApply plans nothing for it.
inline constexpr char kRingPhaseRefused[] = "refused";
// The `reason` on a `refused` push when the call can be answered only from
// Magician's Observe panel (an install where the native path can't take
// it). Any other or no reason is a plain refusal.
inline constexpr char kRefusalReasonUseObserve[] = "use_observe";

// What the WhatsApp page is told to do (its whatsapp_call_apply message).
enum class RingApply { kJoin, kListen, kIgnore, kCancel, kLeave };

// planRingApply (ring.mjs:171-196). `applied` is the decision already sent
// to the WhatsApp tab; join and listen are sent once, and a later ring
// resets the latch.
struct RingPlan {
  RingPlan();
  RingPlan(const RingPlan&);
  RingPlan& operator=(const RingPlan&);
  ~RingPlan();

  std::optional<std::string> applied;
  std::optional<RingApply> apply;
  bool keep_polling = false;
};
RingPlan PlanRingApply(const std::optional<std::string>& applied,
                       std::string_view phase);

}  // namespace magican::signals

#endif  // CHROME_BROWSER_MAGICAN_SIGNALS_WHATSAPP_RING_H_
