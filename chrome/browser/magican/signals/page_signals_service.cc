// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/page_signals_service.h"

#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "chrome/browser/magican/common/automation_link.h"
#include "chrome/browser/magican/signals/ambient_collector.h"
#include "chrome/browser/magican/signals/whatsapp_call_controller.h"
#include "content/public/browser/browser_thread.h"

namespace magican::signals {

namespace {

bool SendThroughLink(std::string_view method, const base::DictValue& params) {
  AutomationLink* link = GetAutomationLink();
  return link && link->SendControlEvent(method, params);
}

}  // namespace

AmbientCollector& GetAmbientCollector() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  static base::NoDestructor<AmbientCollector> collector(
      base::BindRepeating(&SendThroughLink));
  return *collector;
}

WhatsAppCallController& GetWhatsAppCallController() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  static base::NoDestructor<WhatsAppCallController> controller(
      base::BindRepeating(&SendThroughLink));
  return *controller;
}

void OnWhatsAppRingPushed(std::string_view phase,
                          std::string_view call_id,
                          std::string_view reason) {
  GetWhatsAppCallController().OnRingPushed(phase, call_id, reason);
}

}  // namespace magican::signals
