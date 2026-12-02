// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/whatsapp_call_infobar.h"

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/notreached.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/magican/signals/page_signals_service.h"
#include "chrome/grit/generated_resources.h"
#include "components/infobars/content/content_infobar_manager.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/referrer.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "url/gurl.h"

namespace magican::signals {

namespace {

std::u16string ChoiceLabel(RingChoice choice) {
  switch (choice) {
    case RingChoice::kJoin:
      return l10n_util::GetStringUTF16(IDS_MAGICAN_WHATSAPP_CALL_JOIN);
    case RingChoice::kListen:
      return l10n_util::GetStringUTF16(IDS_MAGICAN_WHATSAPP_CALL_LISTEN);
    case RingChoice::kCancel:
      return l10n_util::GetStringUTF16(IDS_MAGICAN_WHATSAPP_CALL_CANCEL);
    case RingChoice::kIgnore:
      return l10n_util::GetStringUTF16(IDS_MAGICAN_WHATSAPP_CALL_IGNORE);
  }
  NOTREACHED();
}

void RunChoice(RingChoice choice, const Offer& shown) {
  GetWhatsAppCallController().OnChoice(choice, shown);
}

}  // namespace

WhatsAppCallInfoBarDelegate::WhatsAppCallInfoBarDelegate(const Offer& offer,
                                                         Refusal refusal)
    : offer_(offer),
      refusal_(refusal),
      layout_(InfoBarLayoutFor(offer.kind, refusal)) {}

WhatsAppCallInfoBarDelegate::~WhatsAppCallInfoBarDelegate() = default;

infobars::InfoBarDelegate::InfoBarIdentifier
WhatsAppCallInfoBarDelegate::GetIdentifier() const {
  return MAGICAN_WHATSAPP_CALL_INFOBAR_DELEGATE;
}

std::u16string WhatsAppCallInfoBarDelegate::GetMessageText() const {
  switch (refusal_) {
    case Refusal::kUseObserve:
      return l10n_util::GetStringUTF16(IDS_MAGICAN_WHATSAPP_CALL_USE_OBSERVE);
    case Refusal::kRefused:
      return l10n_util::GetStringUTF16(IDS_MAGICAN_WHATSAPP_CALL_REFUSED);
    case Refusal::kNone:
      break;
  }
  const std::u16string who =
      offer_.caller.empty()
          ? l10n_util::GetStringUTF16(IDS_MAGICAN_WHATSAPP_CALL_SOMEONE)
          : base::UTF8ToUTF16(offer_.caller);
  return l10n_util::GetStringFUTF16(offer_.kind == OfferKind::kOngoing
                                        ? IDS_MAGICAN_WHATSAPP_CALL_ONGOING
                                        : IDS_MAGICAN_WHATSAPP_CALL_INCOMING,
                                    who);
}

int WhatsAppCallInfoBarDelegate::GetButtons() const {
  return BUTTON_OK | BUTTON_CANCEL | (layout_.extra ? BUTTON_EXTRA : 0);
}

std::u16string WhatsAppCallInfoBarDelegate::GetButtonLabel(
    InfoBarButton button) const {
  switch (button) {
    case BUTTON_OK:
      return layout_.ok_opens_observe
                 ? l10n_util::GetStringUTF16(
                       IDS_MAGICAN_WHATSAPP_CALL_OPEN_OBSERVE)
                 : ChoiceLabel(layout_.ok);
    case BUTTON_CANCEL:
      return ChoiceLabel(layout_.cancel);
    case BUTTON_EXTRA:
      return layout_.extra ? ChoiceLabel(*layout_.extra) : std::u16string();
    case BUTTON_NONE:
      break;
  }
  return std::u16string();
}

bool WhatsAppCallInfoBarDelegate::Accept() {
  if (layout_.ok_opens_observe) {
    OpenObserve();
    // Keep the infobar: the call still rings, and Cancel and Ignore stay.
    return false;
  }
  return Choose(layout_.ok);
}

bool WhatsAppCallInfoBarDelegate::Cancel() {
  return Choose(layout_.cancel);
}

bool WhatsAppCallInfoBarDelegate::ExtraButtonPressed() {
  if (!layout_.extra) {
    return false;
  }
  return Choose(*layout_.extra);
}

std::u16string WhatsAppCallInfoBarDelegate::GetLinkText() const {
  return ChoiceLabel(layout_.link);
}

bool WhatsAppCallInfoBarDelegate::LinkClicked(
    WindowOpenDisposition disposition) {
  return Choose(layout_.link);
}

bool WhatsAppCallInfoBarDelegate::ShouldExpire(
    const NavigationDetails& details) const {
  // The tab helper hides it when the tab leaves http(s); the offer outlives
  // navigations, as the extension's re-delivered banner did.
  return false;
}

bool WhatsAppCallInfoBarDelegate::IsCloseable() const {
  return false;
}

void WhatsAppCallInfoBarDelegate::OpenObserve() {
  content::WebContents* contents =
      infobars::ContentInfoBarManager::WebContentsFromInfoBar(infobar());
  if (!contents) {
    return;
  }
  // Browser-initiated, so the magican:// rewrite to Magician's UI applies.
  contents->OpenURL(
      content::OpenURLParams(GURL(kMagicanObserveUrl), content::Referrer(),
                             WindowOpenDisposition::kNewForegroundTab,
                             ui::PAGE_TRANSITION_AUTO_TOPLEVEL,
                             /*is_renderer_initiated=*/false),
      /*navigation_handle_callback=*/{});
}

bool WhatsAppCallInfoBarDelegate::Choose(RingChoice choice) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&RunChoice, choice, offer_));
  return true;
}

}  // namespace magican::signals
