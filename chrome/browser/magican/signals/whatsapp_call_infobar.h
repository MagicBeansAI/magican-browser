// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SIGNALS_WHATSAPP_CALL_INFOBAR_H_
#define CHROME_BROWSER_MAGICAN_SIGNALS_WHATSAPP_CALL_INFOBAR_H_

#include <string>

#include "chrome/browser/magican/signals/whatsapp_call_controller.h"
#include "components/infobars/core/confirm_infobar_delegate.h"

namespace magican::signals {

// The WhatsApp call offer, shown on every http(s) tab of the automation
// profile in place of the extension's in-page banner
// (whatsapp_call_watch.js:264-311): "<caller or Someone> is calling on
// WhatsApp" with Join as Magican, Listen, Cancel and the Ignore link, or
// "... is on a WhatsApp call" with Listen, Cancel and Ignore. When Magician
// did not take the user's Join or Listen, the same choices come back under
// the refusal text instead (C1 decision on swap-opus-X1-signals-r1 I-1).
// When Magician can answer the call only from its Observe panel, the text
// says so and OK opens Observe (C1 on swap-opus-X1-signals-r2 I-2).
// It survives navigation and has no close button, as the banner had none.
// A choice goes to the call controller in a posted task, so the controller
// can close the infobar on every tab without closing this one under its own
// click.
class WhatsAppCallInfoBarDelegate : public ConfirmInfoBarDelegate {
 public:
  WhatsAppCallInfoBarDelegate(const Offer& offer, Refusal refusal);
  WhatsAppCallInfoBarDelegate(const WhatsAppCallInfoBarDelegate&) = delete;
  WhatsAppCallInfoBarDelegate& operator=(const WhatsAppCallInfoBarDelegate&) =
      delete;
  ~WhatsAppCallInfoBarDelegate() override;

  // ConfirmInfoBarDelegate:
  infobars::InfoBarDelegate::InfoBarIdentifier GetIdentifier() const override;
  std::u16string GetMessageText() const override;
  int GetButtons() const override;
  std::u16string GetButtonLabel(InfoBarButton button) const override;
  bool Accept() override;
  bool Cancel() override;
  bool ExtraButtonPressed() override;
  std::u16string GetLinkText() const override;
  bool LinkClicked(WindowOpenDisposition disposition) override;
  bool ShouldExpire(const NavigationDetails& details) const override;
  bool IsCloseable() const override;

 private:
  // Hands `choice` to the controller after this click returns. Always
  // true: the clicked infobar closes now.
  bool Choose(RingChoice choice);
  // Opens Magician's Observe page in a new foreground tab of this tab's
  // profile. The infobar stays: the call is still ringing.
  void OpenObserve();

  const Offer offer_;
  const Refusal refusal_;
  const InfoBarLayout layout_;
};

}  // namespace magican::signals

#endif  // CHROME_BROWSER_MAGICAN_SIGNALS_WHATSAPP_CALL_INFOBAR_H_
