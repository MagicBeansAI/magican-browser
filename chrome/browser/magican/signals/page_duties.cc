// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/page_duties.h"

#include <utility>

#include "url/gurl.h"
#include "url/origin.h"
#include "url/url_constants.h"

namespace magican::signals {

DocumentDuties DutiesForOrigin(const url::Origin& committed) {
  DocumentDuties duties;
  if (committed.opaque()) {
    return duties;
  }
  // ambient_browsing.js skipped every non-http(s) page (:28-30, :88); the
  // WhatsApp scripts ran only on https://web.whatsapp.com/* top frames.
  duties.ambient = committed.scheme() == url::kHttpScheme ||
                   committed.scheme() == url::kHttpsScheme;
  duties.whatsapp = IsWhatsAppOrigin(committed);
  return duties;
}

bool AmbientOriginMatches(const url::Origin& committed,
                          std::string_view reported) {
  return DutiesForOrigin(committed).ambient &&
         committed.Serialize() == reported;
}

bool IsWhatsAppOrigin(const url::Origin& committed) {
  return !committed.opaque() &&
         committed.IsSameOriginWith(GURL(kWhatsAppOrigin));
}

PageDuties::PageDuties(bool ambient, bool whatsapp)
    : ambient_installed_(ambient), whatsapp_installed_(whatsapp) {}

PageDuties::~PageDuties() = default;

bool PageDuties::SetDormancy(bool ambient_dormant, bool whatsapp_dormant) {
  ambient_dormant_ = ambient_dormant;
  const bool resumed =
      whatsapp_installed_ && whatsapp_dormant_ && !whatsapp_dormant;
  whatsapp_dormant_ = whatsapp_dormant;
  if (whatsapp_dormant_) {
    kept_.reset();
  }
  return resumed;
}

std::optional<RingApply> PageDuties::Apply(RingApply decision,
                                           int occurrence,
                                           base::TimeTicks now) {
  if (!whatsapp()) {
    return std::nullopt;
  }
  if (whatsapp_ready_) {
    return decision;
  }
  kept_ = decision;
  kept_occurrence_ = occurrence;
  kept_at_ = now;
  return std::nullopt;
}

std::optional<RingApply> PageDuties::OnWhatsAppReady(int occurrence,
                                                    base::TimeTicks now) {
  if (!whatsapp_installed_) {
    return std::nullopt;
  }
  // The script says so once per document. Readiness counts even while an
  // extension has the duty: after it lets go, the restarted watcher does not
  // say it again (self-P1signals-r7).
  whatsapp_ready_ = true;
  if (whatsapp_dormant_) {
    kept_.reset();
    return std::nullopt;
  }
  std::optional<RingApply> kept = std::exchange(kept_, std::nullopt);
  if (kept && (kept_occurrence_ != occurrence ||
               now - kept_at_ >= kWhatsAppKeptDecisionLifetime)) {
    return std::nullopt;
  }
  return kept;
}

}  // namespace magican::signals
