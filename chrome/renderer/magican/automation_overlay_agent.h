// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_RENDERER_MAGICAN_AUTOMATION_OVERLAY_AGENT_H_
#define CHROME_RENDERER_MAGICAN_AUTOMATION_OVERLAY_AGENT_H_

#include <string>
#include <string_view>

#include "base/memory/weak_ptr.h"
#include "chrome/common/magican/automation_overlay.mojom.h"
#include "content/public/renderer/render_frame_observer.h"
#include "mojo/public/cpp/bindings/associated_receiver.h"
#include "mojo/public/cpp/bindings/pending_associated_receiver.h"
#include "v8/include/v8-forward.h"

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
  bool EnsureScript();
  void RunScript(std::string_view script);

  // content::RenderFrameObserver:
  void OnDestruct() override;
  void DidCreateNewDocument() override;
  void WillReleaseScriptContext(v8::Local<v8::Context> context,
                                int world_id) override;

  // mojom::AutomationOverlayAgent:
  void SetCursorName(const std::string& name) override;
  void Update(mojom::OverlayState state, bool effects_enabled) override;
  void ShowEffect(mojom::OverlayAction action,
                  mojom::OverlayEffectPhase phase,
                  mojom::OverlayRectPtr rect) override;
  void Clear() override;

  bool script_installed_ = false;
  mojo::AssociatedReceiver<mojom::AutomationOverlayAgent> receiver_{this};
  base::WeakPtrFactory<AutomationOverlayAgent> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_RENDERER_MAGICAN_AUTOMATION_OVERLAY_AGENT_H_
