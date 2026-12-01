// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/page_duties.h"

#include <utility>

namespace magican::signals {

PageDuties::PageDuties(bool ambient, bool whatsapp)
    : ambient_(ambient), whatsapp_(whatsapp) {}

PageDuties::~PageDuties() = default;

void PageDuties::StandDown(bool ambient_dormant, bool whatsapp_dormant) {
  if (ambient_dormant) {
    ambient_ = false;
  }
  if (whatsapp_dormant) {
    whatsapp_ = false;
    kept_.reset();
  }
}

std::optional<RingApply> PageDuties::Apply(RingApply decision,
                                           uint64_t call_id,
                                           base::TimeTicks now) {
  if (!whatsapp_) {
    return std::nullopt;
  }
  if (whatsapp_ready_) {
    return decision;
  }
  kept_ = decision;
  kept_call_id_ = call_id;
  kept_at_ = now;
  return std::nullopt;
}

std::optional<RingApply> PageDuties::OnWhatsAppReady(uint64_t call_id,
                                                    base::TimeTicks now) {
  if (!whatsapp_) {
    return std::nullopt;
  }
  whatsapp_ready_ = true;
  std::optional<RingApply> kept = std::exchange(kept_, std::nullopt);
  if (kept && (kept_call_id_ != call_id ||
               now - kept_at_ >= kWhatsAppKeptDecisionLifetime)) {
    return std::nullopt;
  }
  return kept;
}

}  // namespace magican::signals
