// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_DUTIES_H_
#define CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_DUTIES_H_

#include <stdint.h>

#include <optional>

#include "base/time/time.h"
#include "chrome/browser/magican/signals/whatsapp_ring.h"

namespace magican::signals {

// How long a WhatsApp decision waits for a loading page. About one ring: a
// page that died mid-call never reports it ended, so an older decision may
// belong to a call that is gone, and must not answer a new one.
inline constexpr base::TimeDelta kWhatsAppKeptDecisionLifetime =
    base::Seconds(60);

// The duties one bound document serves, as its PageSignalsHost checks them:
// the ones its scripts started with, less any that an extension took over
// since. Also the WhatsApp decision that waits until the page's script
// can act on it. No //content, so unit tests build it alone. UI thread.
class PageDuties {
 public:
  PageDuties(bool ambient, bool whatsapp);
  PageDuties(const PageDuties&) = delete;
  PageDuties& operator=(const PageDuties&) = delete;
  ~PageDuties();

  bool ambient() const { return ambient_; }
  bool whatsapp() const { return whatsapp_; }
  bool any() const { return ambient_ || whatsapp_; }

  // An enabled extension now declares the content script of each duty
  // marked dormant. That duty stops for this document: its script keeps
  // running until the page navigates, but nothing it reports is taken and
  // nothing is applied to it. The other duty keeps its script and
  // endpoints. A duty that stopped does not restart on the same document
  // (no late injection, design-P1signals §2).
  // Standing down the WhatsApp duty also drops a kept decision.
  void StandDown(bool ambient_dormant, bool whatsapp_dormant);

  // A decision for the WhatsApp page, made during the controller's call
  // `call_id`. Returned to send at once when the page's script is ready
  // (it has its handler and has seen a call). Before that it is kept, a
  // later decision replacing it, and nullopt is returned. Nothing on a page
  // without the WhatsApp duty.
  std::optional<RingApply> Apply(RingApply decision,
                                 uint64_t call_id,
                                 base::TimeTicks now);
  // The page's script is ready. Returns the kept decision to send now if
  // the call is still `call_id` and it was kept less than
  // kWhatsAppKeptDecisionLifetime ago; otherwise it is dropped. Nothing on a
  // page without the WhatsApp duty.
  std::optional<RingApply> OnWhatsAppReady(uint64_t call_id,
                                           base::TimeTicks now);

 private:
  bool ambient_;
  bool whatsapp_;
  bool whatsapp_ready_ = false;
  std::optional<RingApply> kept_;
  uint64_t kept_call_id_ = 0;
  base::TimeTicks kept_at_;
};

}  // namespace magican::signals

#endif  // CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_DUTIES_H_
