// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_RENDERER_MAGICAN_NOTIFIERS_BINDINGS_H_
#define CHROME_RENDERER_MAGICAN_NOTIFIERS_BINDINGS_H_

#include <optional>

#include "base/memory/weak_ptr.h"
#include "chrome/common/magican/notifiers.mojom.h"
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

class NotifiersBindings final : public content::RenderFrameObserver,
                                public mojom::NotifiersClient {
 public:
  explicit NotifiersBindings(content::RenderFrame* frame);
  ~NotifiersBindings() override;

 private:
  void DidCreateScriptContext(v8::Local<v8::Context> context,
                              int32_t world_id) override;
  void WillReleaseScriptContext(v8::Local<v8::Context> context,
                                int32_t world_id) override;
  void DidFinishLoad() override;
  void OnDestruct() override;
  void OnGeometry(mojom::NotifiersGeometryPtr geometry) override;
  void OnCommand(mojom::NotifiersCommand command,
                 int32_t anchor_x,
                 uint32_t revision,
                 const std::string& pending_item_id) override;
  void OnExcerptSaved(const std::string& excerpt_id,
                      int32_t source_tab,
                      uint32_t revision,
                      mojom::NotifiersExcerptOriginPtr origin,
                      bool require_scoped_drop) override;

  void Reset();
  void Probe();
  void Install(bool admitted);
  void Invoke(gin::Arguments* args);
  void Emit(base::Value event);
  void ResolvePageContext(v8::Global<v8::Function> reply,
                          mojom::NotifiersPageContextPtr context);
  void ResolveBool(v8::Global<v8::Function> reply, bool value);
  void ResolveDuration(v8::Global<v8::Function> reply, uint32_t duration_ms);
  void ResolveJson(v8::Global<v8::Function> reply, const std::string& json);
  void Call(v8::Global<v8::Function>& reply, base::Value value);

  bool installed_ = false;
  std::optional<uint32_t> geometry_revision_;
  mojo::Remote<mojom::NotifiersHost> host_;
  mojo::Receiver<mojom::NotifiersClient> client_{this};
  v8::Global<v8::Context> context_;
  v8::Global<v8::Function> listener_;
  base::WeakPtrFactory<NotifiersBindings> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_RENDERER_MAGICAN_NOTIFIERS_BINDINGS_H_
