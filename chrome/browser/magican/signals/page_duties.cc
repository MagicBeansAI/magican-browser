// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/page_duties.h"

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
  }
}

}  // namespace magican::signals
