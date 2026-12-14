// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_RENDERER_MAGICAN_INSTALLED_APP_BINDINGS_H_
#define CHROME_RENDERER_MAGICAN_INSTALLED_APP_BINDINGS_H_

#include <optional>
#include <string>

#include "base/memory/weak_ptr.h"
#include "chrome/common/magican/composer.mojom.h"
#include "content/public/renderer/render_frame_observer.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "v8/include/v8-forward.h"
#include "v8/include/v8-persistent-handle.h"

namespace gin {
class Arguments;
}

namespace magican {

class InstalledAppBindings final : public content::RenderFrameObserver {
 public:
  explicit InstalledAppBindings(content::RenderFrame* frame);
  ~InstalledAppBindings() override;

 private:
  void DidCreateScriptContext(v8::Local<v8::Context> context,
                              int32_t world_id) override;
  void WillReleaseScriptContext(v8::Local<v8::Context> context,
                                int32_t world_id) override;
  void DidFinishLoad() override;
  void OnDestruct() override;

  void Mount(const std::optional<std::string>& entry);
  void Invoke(gin::Arguments* args);
  void PromptReply(v8::Global<v8::Function> callback,
                   const std::optional<std::string>& address);
  void RelayReply(v8::Global<v8::Function> callback,
                  int32_t status,
                  const std::string& body);

  mojo::Remote<mojom::InstalledAppScriptedHost> host_;
  v8::Global<v8::Context> context_;
  base::WeakPtrFactory<InstalledAppBindings> weak_{this};
};

}  // namespace magican

#endif  // CHROME_RENDERER_MAGICAN_INSTALLED_APP_BINDINGS_H_
