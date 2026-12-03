// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/page_signals_tab_helper.h"

#include <utility>

#include "base/functional/bind.h"
#include "chrome/browser/infobars/confirm_infobar_creator.h"
#include "chrome/browser/magican/common/automation_link.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/signals/ambient_collector.h"
#include "chrome/browser/magican/signals/extension_coexistence.h"
#include "chrome/browser/magican/signals/page_duties.h"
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
  no_ai_tab_subscription_ = ObserveNoAiTabChanges(base::BindRepeating(
      &PageSignalsTabHelper::OnNoAiTabChanged, base::Unretained(this)));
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
  // Stop observing first: dropping the host ends its document's call, which
  // tells every other tab to hide the offer, and this one is going away.
  GetWhatsAppCallController().RemoveObserver(this);
  RemoveInfoBar();
  host_.reset();
}

void PageSignalsTabHelper::WillDiscardContents(
    tabs::TabInterface* tab,
    content::WebContents* old_contents,
    content::WebContents* new_contents) {
  // Off the old contents before the host goes: its call ends, and the
  // resulting infobar sync must not touch contents being discarded.
  RemoveInfoBar();
  Observe(new_contents);
  host_.reset();
  SyncInfoBar();
}

bool PageSignalsTabHelper::InAutomationProfile() {
  return web_contents() && !NoAiTab(web_contents()) &&
         IsAutomationProfile(web_contents()->GetBrowserContext());
}

void PageSignalsTabHelper::OnNoAiTabChanged(
    base::WeakPtr<content::WebContents> contents) {
  if (contents && contents.get() == web_contents() && NoAiTab(contents.get())) {
    GetAmbientCollector().DiscardRevoked();
    RemoveInfoBar();
    host_.reset();
  }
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
  // From the committed origin, never the URL: a sandboxed document has an
  // opaque origin and gets nothing (swap-codex-P1signals-r2 #4).
  const DocumentDuties duties =
      DutiesForOrigin(document->GetLastCommittedOrigin());
  const bool ambient = duties.ambient && !ambient_dormant_;
  const bool whatsapp = duties.whatsapp && !whatsapp_dormant_;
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
  const Refusal refusal = controller.refusal();
  // The same offer stays up; a new kind or caller replaces it, as the
  // banner repainted (whatsapp_call_prompt.js:72-84), and so do another
  // call (token), Magician's refusal of a Join or Listen, or its end.
  if (infobar_ && infobar_->owner() && infobar_kind_ == offer.kind &&
      infobar_caller_ == offer.caller && infobar_token_ == offer.token &&
      infobar_refusal_ == refusal) {
    return;
  }
  RemoveInfoBar();
  infobars::ContentInfoBarManager* manager =
      infobars::ContentInfoBarManager::FromWebContents(contents);
  if (!manager) {
    return;
  }
  infobars::InfoBar* infobar = manager->AddInfoBar(CreateConfirmInfoBar(
      std::make_unique<WhatsAppCallInfoBarDelegate>(offer, refusal)));
  if (!infobar) {
    return;
  }
  infobar_ = infobar->AsWeakPtr();
  infobar_kind_ = offer.kind;
  infobar_caller_ = offer.caller;
  infobar_token_ = offer.token;
  infobar_refusal_ = refusal;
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
  // Any change starts the call state from empty and resyncs the infobar on
  // every tab.
  GetWhatsAppCallController().SetDormant(whatsapp_dormant_);
  if (host_) {
    // Only a duty the extension took over stops: its script keeps running,
    // but nothing it reports is taken. The other duty keeps its script and
    // endpoints. The binding stays while the document has any script, so a
    // duty the extension gives back resumes on this document; a WhatsApp
    // watcher restarts with a fresh scan (swap-codex-P1signals-r2 #8).
    host_->SetDormancy(ambient_dormant_, whatsapp_dormant_);
  }
}

void PageSignalsTabHelper::PrimaryPageChanged(content::Page& page) {
  // Automation may have started since this tab last looked, so the
  // extensions are read again before anything binds.
  SyncDormancy();
  RebindPrimaryPage();
  SyncInfoBar();
}

void PageSignalsTabHelper::PrimaryMainFrameRenderProcessGone(
    base::TerminationStatus status) {
  // The page and any call it ran are gone; so are the call's token and its
  // infobar on every tab (swap-codex-P1signals-r2 #6). A reload binds anew.
  host_.reset();
  SyncInfoBar();
}

void PageSignalsTabHelper::WebContentsDestroyed() {
  // The infobars go with the contents. Stop observing them first: the host
  // ending its call resyncs every tab's infobar, and must find none here.
  infobar_.reset();
  Observe(nullptr);
  host_.reset();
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

void PageSignalsTabHelper::OnWhatsAppApply(RingApply decision,
                                           const CallTarget& target) {
  // Only the document that reported the call; every other tab's page
  // (another WhatsApp tab, a replacement document) never sees it.
  if (host_ && host_->document_id() == target.document && host_->whatsapp()) {
    host_->ApplyWhatsApp(decision, target.occurrence);
  }
}

}  // namespace magican::signals
