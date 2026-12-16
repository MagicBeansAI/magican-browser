// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_RENDERER_MAGICAN_SETTINGS_BINDINGS_H_
#define CHROME_RENDERER_MAGICAN_SETTINGS_BINDINGS_H_

#include <string>

#include "base/memory/weak_ptr.h"
#include "chrome/common/magican_settings.mojom.h"
#include "content/public/renderer/render_frame_observer.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "v8/include/v8-forward.h"
#include "v8/include/v8-persistent-handle.h"
#include "v8/include/v8-promise.h"

namespace gin {
class Arguments;
}

namespace magican {

// Installs the main-world API only after the browser admits this document.
class SettingsBindings final : public content::RenderFrameObserver {
 public:
  explicit SettingsBindings(content::RenderFrame* frame);
  ~SettingsBindings() override;

 private:
  void DidCreateScriptContext(v8::Local<v8::Context> context,
                              int32_t world_id) override;
  void WillReleaseScriptContext(v8::Local<v8::Context> context,
                                int32_t world_id) override;
  void DidFinishLoad() override;
  void OnDestruct() override;

  void Probe();
  void Install(bool settings_admitted,
               bool wake_inventory_admitted,
               bool workspace_identity_only,
               bool panel_search,
               bool hosted_workspace_product);
  void Invoke(gin::Arguments* arguments);
  void Reply(v8::Global<v8::Promise::Resolver> resolver,
             const std::string& json);

  bool installed_ = false;
  mojo::Remote<chrome::mojom::MagicanSettings> remote_;
  v8::Global<v8::Context> context_;
  base::WeakPtrFactory<SettingsBindings> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_RENDERER_MAGICAN_SETTINGS_BINDINGS_H_
