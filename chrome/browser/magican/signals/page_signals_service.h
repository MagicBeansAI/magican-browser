// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_SIGNALS_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_SIGNALS_SERVICE_H_

#include <string_view>

namespace magican::signals {

class AmbientCollector;
class WhatsAppCallController;

// The process's one collector and one call controller, as the extension had
// one service worker. Both send through the automation host's control
// connection (magican::GetAutomationLink()); with none open, a send counts
// as failed. UI thread.
AmbientCollector& GetAmbientCollector();
WhatsAppCallController& GetWhatsAppCallController();

// Magican.setWhatsAppRing {phase, callId?, reason?, surface?, profile?}
// (contract browser.sock v1 §14): Magician's ring view changed. Only
// `phase`, `call_id` and `reason` (each empty when absent) drive the
// browser.
void OnWhatsAppRingPushed(std::string_view phase,
                          std::string_view call_id,
                          std::string_view reason);

}  // namespace magican::signals

#endif  // CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_SIGNALS_SERVICE_H_
