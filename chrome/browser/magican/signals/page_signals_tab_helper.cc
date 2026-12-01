// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/page_signals_tab_helper.h"

#include <utility>

#include "base/functional/bind.h"
#include "chrome/browser/infobars/confirm_infobar_creator.h"
#include "chrome/browser/magican/common/automation_link.h"
#include "chrome/browser/magican/signals/extension_coexistence.h"
#include "chrome/browser/magican/signals/page_signals_host.h"
#include "chrome/browser/magican/signals/page_signals_service.h"
#include "chrome/browser/magican/signals/whatsapp_call_infobar.h"
#include "components/infobars/content/content_infobar_manager.h"
#include "components/infobars/core/infobar.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/page.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::signals {

PageSignalsTabHelper::PageSignalsTabHelper(tabs::TabInterface& tab)
    : content::WebContentsObserver(tab.GetContents()) {
  discard_subscription_ = tab.RegisterWillDiscardContents(base::BindRepeating(
      &PageSignalsTabHelper::WillDiscardContents, base::Unretained(this)));
  GetWhatsAppCallController().AddObserver(this);
#if BUILDFLAG(ENABLE_EXTENSIONS)
  // The tab's profile never changes, and its registry outlives its tabs.
  if (extensions::ExtensionRegistry* registry =
          extensions::ExtensionRegistry::Get(tab.GetContents()
                                                 ->GetBrowserContext())) {
    registry_observation_.Observe(registry);
  }
#endif  // BUILDFLAG(ENABLE_EXTENSIONS)
  SyncDormancy();
  // A restored or adopted tab may already show a page; it gets no scripts
  // until its next navigation (no late injection, design-P1signals §2), but
  // it shows a live offer.
  SyncInfoBar();
}

PageSignalsTabHelper::~PageSignalsTabHelper() {
  GetWhatsAppCallController().RemoveObserver(this);
  RemoveInfoBar();
}

void PageSignalsTabHelper::WillDiscardContents(
    tabs::TabInterface* tab,
    content::WebContents* old_contents,
    content::WebContents* new_contents) {
  host_.reset();
  RemoveInfoBar();
  Observe(new_contents);
  SyncInfoBar();
}

bool PageSignalsTabHelper::InAutomationProfile() {
  return web_contents() &&
         IsAutomationProfile(web_contents()->GetBrowserContext());
}

void PageSignalsTabHelper::RebindPrimaryPage() {
  host_.reset();
  if (!InAutomationProfile()) {
    return;
  }
  content::RenderFrameHost* document = web_contents()->GetPrimaryMainFrame();
  // Error pages keep the failed URL, but no content script ever ran in them
  // (their origin is chrome-error://).
  if (document->IsErrorDocument()) {
    return;
  }
  const GURL& url = document->GetLastCommittedURL();
  // ambient_browsing.js skipped every non-http(s) page (:28-30, :88); the
  // WhatsApp scripts ran only on https://web.whatsapp.com/* top frames.
  const bool ambient = url.SchemeIsHTTPOrHTTPS() && !ambient_dormant_;
  const bool whatsapp =
      url::Origin::Create(url).IsSameOriginWith(GURL(kWhatsAppOrigin)) &&
      !whatsapp_dormant_;
  if (!ambient && !whatsapp) {
    return;
  }
  host_ = std::make_unique<PageSignalsHost>(document, ambient, whatsapp);
  host_->Start();
}

void PageSignalsTabHelper::SyncInfoBar() {
  content::WebContents* contents = web_contents();
  const WhatsAppCallController& controller = GetWhatsAppCallController();
  const bool want =
      contents && controller.ShouldShowOffer() && !whatsapp_dormant_ &&
      InAutomationProfile() &&
      contents->GetPrimaryMainFrame()->GetLastCommittedURL()
          .SchemeIsHTTPOrHTTPS();
  if (!want) {
    RemoveInfoBar();
    return;
  }
  const Offer& offer = *controller.offer();
  const bool refused = controller.refused();
  // The same offer stays up; a new kind or caller replaces it, as the
  // banner repainted (whatsapp_call_prompt.js:72-84), and so does Magician's
  // refusal of a Join or Listen, or its end.
  if (infobar_ && infobar_->owner() && infobar_kind_ == offer.kind &&
      infobar_caller_ == offer.caller && infobar_refused_ == refused) {
    return;
  }
  RemoveInfoBar();
  infobars::ContentInfoBarManager* manager =
      infobars::ContentInfoBarManager::FromWebContents(contents);
  if (!manager) {
    return;
  }
  infobars::InfoBar* infobar = manager->AddInfoBar(CreateConfirmInfoBar(
      std::make_unique<WhatsAppCallInfoBarDelegate>(offer, refused)));
  if (!infobar) {
    return;
  }
  infobar_ = infobar->AsWeakPtr();
  infobar_kind_ = offer.kind;
  infobar_caller_ = offer.caller;
  infobar_refused_ = refused;
}

void PageSignalsTabHelper::RemoveInfoBar() {
  base::WeakPtr<infobars::InfoBar> infobar = std::move(infobar_);
  infobar_.reset();
  // A closing infobar has no owner; RemoveSelf() then does nothing.
  if (infobar) {
    infobar->RemoveSelf();
  }
}

void PageSignalsTabHelper::SyncDormancy() {
  if (!web_contents() || !InAutomationProfile()) {
    return;
  }
  content::BrowserContext* context = web_contents()->GetBrowserContext();
  ambient_dormant_ = IsDutyDormant(context, SignalsDuty::kAmbient);
  whatsapp_dormant_ = IsDutyDormant(context, SignalsDuty::kWhatsApp);
  if (host_) {
    // Only a duty the extension took over stops: its script keeps running
    // until the page navigates, but nothing it reports is taken. The other
    // duty keeps its script and endpoints. With neither left, the binding
    // goes.
    host_->StandDown(ambient_dormant_, whatsapp_dormant_);
    if (!host_->serves_any()) {
      host_.reset();
    }
  }
  // Any change starts the call state from empty and resyncs the infobar on
  // every tab.
  GetWhatsAppCallController().SetDormant(whatsapp_dormant_);
}

void PageSignalsTabHelper::PrimaryPageChanged(content::Page& page) {
  // Automation may have started since this tab last looked, so the
  // extensions are read again before anything binds.
  SyncDormancy();
  RebindPrimaryPage();
  SyncInfoBar();
}

void PageSignalsTabHelper::WebContentsDestroyed() {
  host_.reset();
  infobar_.reset();
}

#if BUILDFLAG(ENABLE_EXTENSIONS)
void PageSignalsTabHelper::OnExtensionLoaded(
    content::BrowserContext* browser_context,
    const extensions::Extension* extension) {
  SyncDormancy();
  SyncInfoBar();
}

void PageSignalsTabHelper::OnExtensionUnloaded(
    content::BrowserContext* browser_context,
    const extensions::Extension* extension,
    extensions::UnloadedExtensionReason reason) {
  SyncDormancy();
  SyncInfoBar();
}

void PageSignalsTabHelper::OnShutdown(
    extensions::ExtensionRegistry* registry) {
  registry_observation_.Reset();
}
#endif  // BUILDFLAG(ENABLE_EXTENSIONS)

void PageSignalsTabHelper::OnWhatsAppOfferChanged() {
  SyncInfoBar();
}

void PageSignalsTabHelper::OnWhatsAppApply(RingApply decision) {
  if (host_ && host_->whatsapp()) {
    host_->ApplyWhatsApp(decision);
  }
}

}  // namespace magican::signals
