// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_SIGNALS_TAB_HELPER_H_
#define CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_SIGNALS_TAB_HELPER_H_

#include <memory>
#include <string>

#include "base/callback_list.h"
#include "base/memory/weak_ptr.h"
#include "base/process/kill.h"
#include "base/scoped_observation.h"
#include "chrome/browser/magican/signals/whatsapp_call_controller.h"
#include "content/public/browser/web_contents_observer.h"
#include "extensions/buildflags/buildflags.h"

#if BUILDFLAG(ENABLE_EXTENSIONS)
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/extension_registry_observer.h"
#endif  // BUILDFLAG(ENABLE_EXTENSIONS)

namespace infobars {
class InfoBar;
}  // namespace infobars

namespace tabs {
class TabInterface;
}  // namespace tabs

namespace magican::signals {

class PageSignalsHost;

// One per tab of a regular profile, created by TabFeatures only with
// --magican-native-automation. In the automation profile it binds the page
// signals agent of each new primary page (ambient capture on http(s) pages,
// the call watch on WhatsApp Web), forwards Magician's ring decisions to a
// WhatsApp page, and shows the call infobar while there is an offer. Each
// duty stays dormant while an enabled extension declares its content script.
// Nothing runs in other profiles; incognito tabs never get one. UI thread.
class PageSignalsTabHelper
    : public content::WebContentsObserver,
#if BUILDFLAG(ENABLE_EXTENSIONS)
      public extensions::ExtensionRegistryObserver,
#endif  // BUILDFLAG(ENABLE_EXTENSIONS)
      public WhatsAppCallController::Observer {
 public:
  explicit PageSignalsTabHelper(tabs::TabInterface& tab);
  PageSignalsTabHelper(const PageSignalsTabHelper&) = delete;
  PageSignalsTabHelper& operator=(const PageSignalsTabHelper&) = delete;
  ~PageSignalsTabHelper() override;

 private:
  // The tab's contents are being replaced (discard): follow the new ones.
  void WillDiscardContents(tabs::TabInterface* tab,
                           content::WebContents* old_contents,
                           content::WebContents* new_contents);

  bool InAutomationProfile();
  // Drops the current page's binding and binds the primary page, if a duty
  // applies to it.
  void RebindPrimaryPage();
  void OnNoAiTabChanged(base::WeakPtr<content::WebContents> contents);
  base::CallbackListSubscription no_ai_tab_subscription_;
  // Shows, replaces or hides the call infobar to match the controller.
  void SyncInfoBar();
  void RemoveInfoBar();
  // Re-reads the extensions' content scripts; stops on the bound page the
  // duties that became dormant and resumes the ones an extension gave back
  // (the binding stays while the page has any script), and tells the call
  // controller (which resyncs every tab's infobar when that changes
  // anything).
  void SyncDormancy();

  // content::WebContentsObserver:
  void PrimaryPageChanged(content::Page& page) override;
  void PrimaryMainFrameRenderProcessGone(
      base::TerminationStatus status) override;
  void WebContentsDestroyed() override;

#if BUILDFLAG(ENABLE_EXTENSIONS)
  // extensions::ExtensionRegistryObserver:
  void OnExtensionLoaded(content::BrowserContext* browser_context,
                         const extensions::Extension* extension) override;
  void OnExtensionUnloaded(content::BrowserContext* browser_context,
                           const extensions::Extension* extension,
                           extensions::UnloadedExtensionReason reason) override;
  void OnShutdown(extensions::ExtensionRegistry* registry) override;
#endif  // BUILDFLAG(ENABLE_EXTENSIONS)

  // WhatsAppCallController::Observer:
  void OnWhatsAppOfferChanged() override;
  void OnWhatsAppApply(RingApply decision, const CallTarget& target) override;

  base::CallbackListSubscription discard_subscription_;
  std::unique_ptr<PageSignalsHost> host_;
  bool ambient_dormant_ = false;
  bool whatsapp_dormant_ = false;

  // The infobar this tab shows, and the offer it shows.
  base::WeakPtr<infobars::InfoBar> infobar_;
  OfferKind infobar_kind_ = OfferKind::kIncoming;
  std::string infobar_caller_;
  std::string infobar_token_;
  Refusal infobar_refusal_ = Refusal::kNone;

#if BUILDFLAG(ENABLE_EXTENSIONS)
  base::ScopedObservation<extensions::ExtensionRegistry,
                          extensions::ExtensionRegistryObserver>
      registry_observation_{this};
#endif  // BUILDFLAG(ENABLE_EXTENSIONS)
};

}  // namespace magican::signals

#endif  // CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_SIGNALS_TAB_HELPER_H_
