// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_RENDERER_MAGICAN_THREAD_BINDINGS_H_
#define CHROME_RENDERER_MAGICAN_THREAD_BINDINGS_H_

#include "base/memory/weak_ptr.h"
#include "chrome/common/magican_thread_binding.mojom.h"
#include "content/public/renderer/render_frame_observer.h"
#include "mojo/public/cpp/bindings/receiver.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "v8/include/v8.h"

namespace gin {
class Arguments;
}

namespace magican {

class ThreadBindings final : public content::RenderFrameObserver,
                             public chrome::mojom::ThreadBindingObserver {
 public:
  explicit ThreadBindings(content::RenderFrame* frame);
  ~ThreadBindings() override;

 private:
  void DidCreateScriptContext(v8::Local<v8::Context> context,
                              int32_t world_id) override;
  void DidFinishLoad() override;
  void WillReleaseScriptContext(v8::Local<v8::Context> context,
                                int32_t world_id) override;
  void OnDestruct() override;

  void TryObserve();
  void OnInitial(chrome::mojom::ThreadBindingUpdatePtr update);
  void OnBindingChanged(chrome::mojom::ThreadBindingUpdatePtr update) override;
  void OnDisconnected();

  void GetBinding(gin::Arguments* args);
  void TakeThreadAction(gin::Arguments* args);
  void ReportThreadPurpose(gin::Arguments* args);
  void ReplyWithAction(v8::Global<v8::Promise::Resolver> resolver,
                       chrome::mojom::ThreadActionPtr action);
  void Reply(v8::Global<v8::Promise::Resolver> resolver,
             chrome::mojom::ThreadBindingUpdatePtr update);
  void Publish();
  void Reset();

  v8::Global<v8::Context> context_;
  v8::Global<v8::Function> publisher_;
  mojo::Remote<chrome::mojom::MagicanThreadBinding> remote_;
  mojo::Receiver<chrome::mojom::ThreadBindingObserver> receiver_{this};
  chrome::mojom::ThreadBindingUpdatePtr current_;
  bool observing_ = false;
  bool retry_after_observe_ = false;
  base::WeakPtrFactory<ThreadBindings> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_RENDERER_MAGICAN_THREAD_BINDINGS_H_
