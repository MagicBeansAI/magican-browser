// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_RENDERER_MAGICAN_AUTOMATION_OVERLAY_AGENT_H_
#define CHROME_RENDERER_MAGICAN_AUTOMATION_OVERLAY_AGENT_H_

#include <stdint.h>

#include <string_view>

#include "base/memory/weak_ptr.h"
#include "chrome/common/magican/automation_overlay.mojom.h"
#include "content/public/renderer/render_frame_observer.h"
#include "mojo/public/cpp/bindings/associated_receiver.h"
#include "mojo/public/cpp/bindings/associated_remote.h"
#include "mojo/public/cpp/bindings/pending_associated_receiver.h"
#include "v8/include/v8.h"

namespace blink {
class AssociatedInterfaceRegistry;
}

namespace magican {

class AutomationOverlayAgent final : public content::RenderFrameObserver,
                                     public mojom::AutomationOverlayAgent {
 public:
  static void MaybeCreate(content::RenderFrame* frame,
                          blink::AssociatedInterfaceRegistry* registry);

 private:
  AutomationOverlayAgent(content::RenderFrame* frame,
                         blink::AssociatedInterfaceRegistry* registry);
  ~AutomationOverlayAgent() override;

  void Bind(
      mojo::PendingAssociatedReceiver<mojom::AutomationOverlayAgent> receiver);
  void OnDisconnect();
  v8::Isolate* GetIsolate() const;
  void RequestAction(std::string_view action,
                     bool is_trusted,
                     uint64_t revision);
  static void RequestActionFromScript(
      const v8::FunctionCallbackInfo<v8::Value>& args);
  bool EnsureScript();
  void RunScript(std::string_view script);

  // content::RenderFrameObserver:
  void OnDestruct() override;
  void DidCreateNewDocument() override;
  void WillReleaseScriptContext(v8::Local<v8::Context> context,
                                int world_id) override;
  void DidCreateScriptContext(v8::Local<v8::Context> context,
                              int world_id) override;

  // mojom::AutomationOverlayAgent:
  void BindHost(mojo::PendingAssociatedRemote<mojom::AutomationOverlayHost>
                    host) override;
  void Update(mojom::OverlayState state,
              bool effects_enabled,
              bool controls_enabled,
              bool action_pending,
              uint64_t revision) override;
  void ShowEffect(mojom::OverlayAction action,
                  mojom::OverlayEffectPhase phase,
                  mojom::OverlayRectPtr rect) override;
  void Clear() override;

  bool script_installed_ = false;
  mojo::AssociatedReceiver<mojom::AutomationOverlayAgent> receiver_{this};
  mojo::AssociatedRemote<mojom::AutomationOverlayHost> host_;
  base::WeakPtrFactory<AutomationOverlayAgent> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_RENDERER_MAGICAN_AUTOMATION_OVERLAY_AGENT_H_
