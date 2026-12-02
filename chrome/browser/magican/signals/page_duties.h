// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_DUTIES_H_
#define CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_DUTIES_H_

#include <optional>
#include <string_view>

#include "base/time/time.h"
#include "chrome/browser/magican/signals/whatsapp_ring.h"

namespace url {
class Origin;
}  // namespace url

namespace magican::signals {

// How long a WhatsApp decision waits for a loading page. About one ring: a
// page that died mid-call never reports it ended, so an older decision may
// belong to a call that is gone, and must not answer a new one.
inline constexpr base::TimeDelta kWhatsAppKeptDecisionLifetime =
    base::Seconds(60);

// Which duties a document gets, from its committed origin, never its URL:
// a sandboxed document (CSP `sandbox` without allow-same-origin) has an
// opaque origin while its URL still looks like an http(s) or WhatsApp one
// (swap-codex-P1signals-r2 #4). Opaque origins get nothing. Ambient capture
// needs an http(s) origin; the call watch needs exactly
// https://web.whatsapp.com.
struct DocumentDuties {
  bool ambient = false;
  bool whatsapp = false;
};
DocumentDuties DutiesForOrigin(const url::Origin& committed);
// An ambient signal's `origin` field against its document's committed
// origin: equal serializations, and never an opaque one.
bool AmbientOriginMatches(const url::Origin& committed,
                          std::string_view reported);
// Whether a document with this committed origin may report rings or get
// WhatsApp decisions.
bool IsWhatsAppOrigin(const url::Origin& committed);

// The duties one bound document serves, as its PageSignalsHost checks them:
// the ones its scripts started with (installed), less any an extension
// takes over for now (dormant). Also the WhatsApp decision that waits until
// the page's script can act on it. No //content, so unit tests build it
// alone. UI thread.
class PageDuties {
 public:
  PageDuties(bool ambient, bool whatsapp);
  PageDuties(const PageDuties&) = delete;
  PageDuties& operator=(const PageDuties&) = delete;
  ~PageDuties();

  // An installed duty that no extension has taken over.
  bool ambient() const { return ambient_installed_ && !ambient_dormant_; }
  bool whatsapp() const { return whatsapp_installed_ && !whatsapp_dormant_; }
  // Whether the document has any script at all; the binding stays while it
  // does, so a duty an extension gave back resumes (no late injection: a
  // duty never installed here never starts).
  bool any_installed() const {
    return ambient_installed_ || whatsapp_installed_;
  }

  // Which duties an enabled extension now declares the content script of.
  // A dormant duty takes nothing from its script and applies nothing to
  // it; its script keeps running. Standing the WhatsApp duty down drops a
  // kept decision. Returns true when the installed WhatsApp duty comes back
  // (the extension was disabled or unloaded), so the caller can restart the
  // page's watcher with a fresh scan (swap-codex-P1signals-r2 #8).
  bool SetDormancy(bool ambient_dormant, bool whatsapp_dormant);

  // A decision for the WhatsApp page's call `occurrence`. Returned to send
  // at once when the page's script is ready (it has its handler and has
  // seen a call). Before that it is kept, a later decision replacing it,
  // and nullopt is returned. Nothing while the WhatsApp duty is off.
  std::optional<RingApply> Apply(RingApply decision,
                                 int occurrence,
                                 base::TimeTicks now);
  // The page's script is ready and its live call is `occurrence`. Returns
  // the kept decision to send now if it was for that call and kept less
  // than kWhatsAppKeptDecisionLifetime ago; otherwise it is dropped.
  // Readiness is recorded even while the WhatsApp duty is dormant (the
  // script announces it once), but nothing is returned then.
  std::optional<RingApply> OnWhatsAppReady(int occurrence,
                                           base::TimeTicks now);

 private:
  const bool ambient_installed_;
  const bool whatsapp_installed_;
  bool ambient_dormant_ = false;
  bool whatsapp_dormant_ = false;
  bool whatsapp_ready_ = false;
  std::optional<RingApply> kept_;
  int kept_occurrence_ = 0;
  base::TimeTicks kept_at_;
};

}  // namespace magican::signals

#endif  // CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_DUTIES_H_
