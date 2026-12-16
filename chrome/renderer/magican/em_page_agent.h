// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_RENDERER_MAGICAN_EM_PAGE_AGENT_H_
#define CHROME_RENDERER_MAGICAN_EM_PAGE_AGENT_H_

#include <string>

#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "chrome/common/magican/em_page.mojom.h"
#include "content/public/renderer/render_frame_observer.h"
#include "mojo/public/cpp/bindings/associated_receiver.h"
#include "mojo/public/cpp/bindings/associated_remote.h"
#include "mojo/public/cpp/bindings/pending_associated_receiver.h"
#include "mojo/public/cpp/bindings/pending_associated_remote.h"

namespace blink {
class AssociatedInterfaceRegistry;
}  // namespace blink

namespace magican {

// Observes the main frame for Everyday Magic. It does not run page script.
// It reports geometry and, when asked, whether the selection is private.
// It does not decide that a moment is sent. Deletes itself with the frame.
// Built on every desktop platform. The browser arms it only on macOS and Linux.
class EmPageAgent final : public content::RenderFrameObserver,
                          public mojom::EmPageAgent {
 public:
  static void MaybeCreate(content::RenderFrame* frame,
                          blink::AssociatedInterfaceRegistry* registry);

  EmPageAgent(const EmPageAgent&) = delete;
  EmPageAgent& operator=(const EmPageAgent&) = delete;

 private:
  EmPageAgent(content::RenderFrame* frame,
              blink::AssociatedInterfaceRegistry* registry);
  ~EmPageAgent() override;

  void Bind(mojo::PendingAssociatedReceiver<mojom::EmPageAgent> receiver);
  void Stop();
  void Poll();

  // content::RenderFrameObserver:
  void OnDestruct() override;
  void DidCreateNewDocument() override;
  void DidChangeScrollOffset(blink::mojom::ScrollType type) override;

  // mojom::EmPageAgent:
  void Arm(mojo::PendingAssociatedRemote<mojom::EmPageHost> host,
           bool reading_enabled) override;
  void Disarm() override;
  void SelectionIsPrivate(SelectionIsPrivateCallback callback) override;
  void ReadVisibleExcerpt(ReadVisibleExcerptCallback callback) override;
  void CancelVisibleExcerpt() override;

  bool armed_ = false;
  // Set by DidChangeScrollOffset when the type is kUser, then consumed by
  // the next Reading sample. A later non-user scroll clears it first.
  bool user_scroll_unreported_ = false;
  mojo::AssociatedReceiver<mojom::EmPageAgent> receiver_{this};
  mojo::AssociatedRemote<mojom::EmPageHost> host_;
  base::RepeatingTimer poll_timer_;
  base::WeakPtrFactory<EmPageAgent> weak_factory_{this};
  base::WeakPtrFactory<EmPageAgent> excerpt_authority_{this};
};

}  // namespace magican

#endif  // CHROME_RENDERER_MAGICAN_EM_PAGE_AGENT_H_
