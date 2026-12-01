// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_SIGNALS_HOST_H_
#define CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_SIGNALS_HOST_H_

#include <stdint.h>

#include "base/values.h"
#include "chrome/browser/magican/signals/page_duties.h"
#include "chrome/browser/magican/signals/whatsapp_call_controller.h"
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
// must name the document's own committed origin, and ring reports must come
// from a document whose committed origin is https://web.whatsapp.com (never
// an opaque one). A duty that an extension takes over stops here alone, and
// resumes when the extension lets go; the other keeps reporting. Each host
// is one DocumentId for the call controller: its destruction ends that
// document's live call. Owned by the tab's PageSignalsTabHelper, which
// replaces it on every primary page change and drops it on a renderer
// crash. UI thread.
class PageSignalsHost : public mojom::PageSignalsHost {
 public:
  PageSignalsHost(content::RenderFrameHost* document,
                  bool ambient,
                  bool whatsapp);
  PageSignalsHost(const PageSignalsHost&) = delete;
  PageSignalsHost& operator=(const PageSignalsHost&) = delete;
  // Ends this document's live call, if it has it (OnDocumentGone).
  ~PageSignalsHost() override;

  // Binds the document's agent and sends it the scripts.
  void Start();
  // Tells this WhatsApp page to apply `decision` to its call `occurrence`;
  // dropped unless that is the call it last reported ringing. A page whose
  // script is not ready yet (no handler, or no call seen) gets it once it
  // is (WhatsAppReady), unless the call changed meanwhile. The page script
  // drops it too unless the call it shows is still `occurrence`.
  void ApplyWhatsApp(RingApply decision, int occurrence);
  // See PageDuties::SetDormancy. A WhatsApp duty that comes back restarts
  // the page's watcher, which then reports what it sees as a new call.
  void SetDormancy(bool ambient_dormant, bool whatsapp_dormant);

  DocumentId document_id() const { return document_id_; }
  bool whatsapp() const { return duties_.whatsapp(); }

 private:
  // The bound document's frame while it is still the primary main
  // document, else null.
  content::RenderFrameHost* BoundPrimaryDocument();

  // mojom::PageSignalsHost:
  void AmbientSignal(base::DictValue signal) override;
  void WhatsAppRing(base::DictValue ring) override;
  void WhatsAppIgnore(int32_t occurrence) override;
  void WhatsAppReady() override;

  const content::WeakDocumentPtr document_;
  const DocumentId document_id_;
  PageDuties duties_;
  // The call this page last reported ringing or ongoing (0: none yet).
  int live_occurrence_ = 0;
  mojo::AssociatedRemote<mojom::PageSignalsAgent> agent_;
  mojo::AssociatedReceiver<mojom::PageSignalsHost> receiver_{this};
};

}  // namespace magican::signals

#endif  // CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_SIGNALS_HOST_H_
