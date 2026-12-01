// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_RENDERER_MAGICAN_PAGE_SIGNALS_AGENT_H_
#define CHROME_RENDERER_MAGICAN_PAGE_SIGNALS_AGENT_H_

#include <stdint.h>

#include <string>
#include <string_view>

#include "base/memory/weak_ptr.h"
#include "chrome/common/magican/page_signals.mojom.h"
#include "content/public/renderer/render_frame_observer.h"
#include "content/public/renderer/render_frame_observer_tracker.h"
#include "mojo/public/cpp/bindings/associated_receiver.h"
#include "mojo/public/cpp/bindings/associated_remote.h"
#include "mojo/public/cpp/bindings/pending_associated_receiver.h"
#include "mojo/public/cpp/bindings/pending_associated_remote.h"
#include "v8/include/v8-forward.h"

namespace blink {
class AssociatedInterfaceRegistry;
}  // namespace blink

namespace magican {

// Runs the Magican extension's ambient browsing and WhatsApp call scripts in
// the main frame's ISOLATED_WORLD_ID_MAGICAN_PAGE_SIGNALS world, with
// chrome.runtime replaced by a `magican` object in that world only:
// magican.ambientSignal(signal), magican.whatsappRing(report),
// magican.whatsappIgnore(occurrence) and magican.whatsappReady(). The browser decides
// what runs (Start) and checks every report. Deletes itself with its frame.
class PageSignalsAgent final
    : public content::RenderFrameObserver,
      public content::RenderFrameObserverTracker<PageSignalsAgent>,
      public mojom::PageSignalsAgent {
 public:
  static void MaybeCreate(content::RenderFrame* frame,
                          blink::AssociatedInterfaceRegistry* registry);

  PageSignalsAgent(const PageSignalsAgent&) = delete;
  PageSignalsAgent& operator=(const PageSignalsAgent&) = delete;

 private:
  PageSignalsAgent(content::RenderFrame* frame,
                   blink::AssociatedInterfaceRegistry* registry);
  ~PageSignalsAgent() override;

  void Bind(mojo::PendingAssociatedReceiver<mojom::PageSignalsAgent> receiver);
  void ResetBindings();
  void RunInWorld(std::string_view script);

  // The `magican` functions. They find the agent from the calling context's
  // frame, so no raw pointer lives in V8.
  static PageSignalsAgent* FromCallback(
      const v8::FunctionCallbackInfo<v8::Value>& args);
  static void AmbientSignalFromScript(
      const v8::FunctionCallbackInfo<v8::Value>& args);
  static void WhatsAppRingFromScript(
      const v8::FunctionCallbackInfo<v8::Value>& args);
  static void WhatsAppIgnoreFromScript(
      const v8::FunctionCallbackInfo<v8::Value>& args);
  static void WhatsAppReadyFromScript(
      const v8::FunctionCallbackInfo<v8::Value>& args);

  // content::RenderFrameObserver:
  void OnDestruct() override;
  void DidCreateNewDocument() override;
  void DidCreateScriptContext(v8::Local<v8::Context> context,
                              int32_t world_id) override;

  // mojom::PageSignalsAgent:
  void Start(bool ambient,
             bool whatsapp,
             const std::string& ambient_js,
             const std::string& whatsapp_js,
             mojo::PendingAssociatedRemote<mojom::PageSignalsHost> host)
      override;
  void ApplyWhatsApp(mojom::WhatsAppApply decision,
                     int32_t occurrence) override;
  void RestartWhatsApp() override;

  // The scripts ran in this document; a later Start only rebinds the host.
  bool started_ = false;
  bool whatsapp_started_ = false;
  // The WhatsApp script in this document called magican.whatsappReady():
  // its handler is installed and it has seen a call.
  bool whatsapp_ready_ = false;
  mojo::AssociatedReceiver<mojom::PageSignalsAgent> receiver_{this};
  mojo::AssociatedRemote<mojom::PageSignalsHost> host_;
  base::WeakPtrFactory<PageSignalsAgent> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_RENDERER_MAGICAN_PAGE_SIGNALS_AGENT_H_
