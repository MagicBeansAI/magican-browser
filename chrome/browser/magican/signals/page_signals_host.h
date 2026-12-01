// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_SIGNALS_HOST_H_
#define CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_SIGNALS_HOST_H_

#include "base/values.h"
#include "chrome/browser/magican/signals/page_duties.h"
#include "chrome/browser/magican/signals/whatsapp_ring.h"
#include "chrome/common/magican/page_signals.mojom.h"
#include "content/public/browser/weak_document_ptr.h"
#include "mojo/public/cpp/bindings/associated_receiver.h"
#include "mojo/public/cpp/bindings/associated_remote.h"

namespace content {
class RenderFrameHost;
}  // namespace content

namespace magican::signals {

// The browser end of one document's page-signals agent: starts the scripts
// and checks every report before it reaches the collector or the call
// controller (design-P1signals §2, "Host validation"). Reports count only
// while the document is the bound primary main document; ambient signals
// must name the document's own origin, and ring reports must come from
// https://web.whatsapp.com. A duty that an extension takes over stops here
// alone; the other keeps reporting. Owned by the tab's PageSignalsTabHelper,
// which replaces it on every primary page change. UI thread.
class PageSignalsHost : public mojom::PageSignalsHost {
 public:
  PageSignalsHost(content::RenderFrameHost* document,
                  bool ambient,
                  bool whatsapp);
  PageSignalsHost(const PageSignalsHost&) = delete;
  PageSignalsHost& operator=(const PageSignalsHost&) = delete;
  ~PageSignalsHost() override;

  // Binds the document's agent and sends it the scripts.
  void Start();
  // Tells a WhatsApp page to apply `decision`; ignored on other pages. A
  // page whose script is not ready yet (no handler, or no call seen) gets
  // it once it is (WhatsAppReady), unless the call changed meanwhile.
  void ApplyWhatsApp(RingApply decision);
  // See PageDuties::StandDown.
  void StandDown(bool ambient_dormant, bool whatsapp_dormant);

  bool whatsapp() const { return duties_.whatsapp(); }
  // False once every duty it started with stood down.
  bool serves_any() const { return duties_.any(); }

 private:
  // The bound document's frame while it is still the primary main
  // document, else null.
  content::RenderFrameHost* BoundPrimaryDocument();

  // mojom::PageSignalsHost:
  void AmbientSignal(base::DictValue signal) override;
  void WhatsAppRing(base::DictValue ring) override;
  void WhatsAppIgnore() override;
  void WhatsAppReady() override;

  const content::WeakDocumentPtr document_;
  PageDuties duties_;
  mojo::AssociatedRemote<mojom::PageSignalsAgent> agent_;
  mojo::AssociatedReceiver<mojom::PageSignalsHost> receiver_{this};
};

}  // namespace magican::signals

#endif  // CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_SIGNALS_HOST_H_
