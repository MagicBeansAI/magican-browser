// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_RENDERER_MAGICAN_COMPOSER_BINDINGS_H_
#define CHROME_RENDERER_MAGICAN_COMPOSER_BINDINGS_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/memory/weak_ptr.h"
#include "chrome/common/magican/composer.mojom.h"
#include "content/public/renderer/render_frame_observer.h"
#include "mojo/public/cpp/bindings/receiver.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "v8/include/v8-forward.h"
#include "v8/include/v8-persistent-handle.h"

namespace base {
class Value;
}
namespace gin {
class Arguments;
}

namespace magican {

class ComposerBindings final : public content::RenderFrameObserver,
                               public mojom::ComposerClient {
 public:
  explicit ComposerBindings(content::RenderFrame* frame);
  ~ComposerBindings() override;

 private:
  void DidCreateScriptContext(v8::Local<v8::Context> context,
                              int32_t world_id) override;
  void WillReleaseScriptContext(v8::Local<v8::Context> context,
                                int32_t world_id) override;
  void DidFinishLoad() override;
  void OnDestruct() override;

  void OnTabState(mojom::ComposerTabStatePtr state) override;
  void OnGoChrome(mojom::ComposerGoChromePtr chrome) override;
  void OnSelection(const std::optional<std::string>& text,
                   bool trimmed) override;
  void OnFocusRequest(mojom::ComposerFocusReason reason) override;
  void OnGlance(const std::string& tab_revision, uint32_t idea) override;
  void OnModeRequest(const std::string& tab_revision,
                     mojom::ComposerMode mode) override;
  void OnRunBarRequest(const std::string& request_id,
                       const std::string& tab_revision,
                       mojom::ComposerMode mode,
                       int64_t expires_at_ms) override;
  void OnRunBarRequestCancelled(const std::string& request_id) override;
  void OnPanelRoom(mojom::ComposerPanelRoomPtr room) override;
  void OnPageInteraction(const std::string& tab_revision,
                         bool is_scroll) override;
  void OnFeedConversation(const std::string& request_id,
                          const std::string& session_id,
                          const std::string& tab_revision,
                          const std::string& principal,
                          const std::string& workspace,
                          int64_t expires_at_ms) override;
  void OnFeedConversationCancelled(const std::string& request_id) override;
  void OnCapturedAsk(const std::string& request_id,
                     const std::string& tab_revision,
                     const std::string& principal,
                     const std::string& workspace,
                     int64_t expires_at_ms,
                     const std::string& draft_prompt) override;
  void OnLoomConversation(const std::string& request_id,
                          const std::string& kind,
                          const std::string& id,
                          const std::string& tab_revision,
                          const std::string& principal,
                          const std::string& workspace,
                          int64_t expires_at_ms) override;
  void OnFeedQuickStart(const std::string& request_id,
                        mojom::ComposerMode mode,
                        const std::string& tab_revision,
                        const std::string& principal,
                        const std::string& workspace,
                        int64_t expires_at_ms,
                        bool blank) override;

  void OnFeedDraft(const std::string& request_id,
                   mojom::ComposerMode mode,
                   const std::string& text,
                   const std::string& tab_revision,
                   const std::string& principal,
                   const std::string& workspace,
                   int64_t expires_at_ms,
                   const std::string& group_context_json) override;

  void OnStudioDraft(const std::string& request_id,
                     const std::string& text,
                     const std::string& studio_url,
                     const std::string& tab_revision,
                     const std::string& principal,
                     const std::string& workspace,
                     int64_t expires_at_ms,
                     const std::string& context_json) override;
  void OnPreviewElementPicked(const std::string& tab_revision) override;
  void OnFloorLinkDraft(const std::string& request_id,
                        const std::string& text,
                        const std::string& tab_revision,
                        const std::string& principal,
                        const std::string& workspace,
                        int64_t expires_at_ms) override;
  void OnScreenAskDraft(const std::string& request_id,
                        const std::string& text,
                        const std::string& tab_revision,
                        const std::string& principal,
                        const std::string& workspace,
                        int64_t expires_at_ms,
                        mojom::ComposerTabCapturePtr capture) override;

  void Reset();
  void Probe();
  void Install(bool admitted, bool panel);
  void Invoke(gin::Arguments* arguments);
  void ResolveAccept(v8::Global<v8::Function> reply, bool accepted);
  void ResolveFloorLinkAuthorization(const std::string& request_id,
                                     v8::Global<v8::Function> reply,
                                     const std::string& delivery_token);
  void ResolveUnknownFloorLinkCommit(v8::Global<v8::Function> reply);
  void ResolveString(v8::Global<v8::Function> reply, const std::string& value);
  void ResolvePageText(v8::Global<v8::Function> reply,
                       const std::string& text,
                       const std::string& permit);
  void ResolveTabCapture(v8::Global<v8::Function> reply,
                         mojom::ComposerTabCapturePtr capture);
  void ResolvePageContext(v8::Global<v8::Function> reply,
                          mojom::ComposerPageContextPtr context);
  void ResolveCapturedAsk(v8::Global<v8::Function> reply,
                          mojom::ComposerCapturedAskPreviewPtr preview);
  void ResolveThreadTab(v8::Global<v8::Function> reply,
                        mojom::ComposerThreadBindingPtr binding);
  void ResolveThreadFollow(v8::Global<v8::Function> reply, bool applied);
  void ResolveState(v8::Global<v8::Function> reply,
                    mojom::ComposerTabStatePtr state);
  void ResolvePanelRoom(v8::Global<v8::Function> reply,
                        mojom::ComposerPanelRoomPtr room);
  void ResolveSuggestions(v8::Global<v8::Function> reply,
                          mojom::ComposerGoSuggestionsPtr suggestions);
  void Call(v8::Global<v8::Function>& callback,
            std::string_view event,
            base::Value value);

  bool installed_ = false;
  mojo::Remote<mojom::ComposerHost> host_;
  mojo::Receiver<mojom::ComposerClient> client_{this};
  v8::Global<v8::Context> context_;
  v8::Global<v8::Function> listener_;
  std::string floor_link_offer_id_;
  std::string floor_link_delivery_token_;
  base::WeakPtrFactory<ComposerBindings> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_RENDERER_MAGICAN_COMPOSER_BINDINGS_H_
