// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_RENDERER_MAGICAN_THEME_BINDINGS_H_
#define CHROME_RENDERER_MAGICAN_THEME_BINDINGS_H_

#include <optional>
#include <string>

#include "base/memory/weak_ptr.h"
#include "chrome/common/magican_theme.mojom.h"
#include "content/public/renderer/render_frame_observer.h"
#include "mojo/public/cpp/bindings/receiver.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "v8/include/v8-forward.h"
#include "v8/include/v8-persistent-handle.h"

namespace gin {
class Arguments;
}

namespace magican {

// Installs window.magican.theme after the browser admits the document.
// The browser also determines whether to expose the picker controls.
class ThemeBindings final : public content::RenderFrameObserver,
                            public chrome::mojom::MagicanThemeObserver {
 public:
  explicit ThemeBindings(content::RenderFrame* frame);
  ~ThemeBindings() override;

 private:
  void DidCreateScriptContext(v8::Local<v8::Context> context,
                              int32_t world_id) override;
  void WillReleaseScriptContext(v8::Local<v8::Context> context,
                                int32_t world_id) override;
  void DidCreateDocumentElement() override;
  void DidFinishLoad() override;
  void OnDestruct() override;

  void OnPreferenceChanged() override;
  void OnLookChanged(const std::string& look) override;
  void OnAmbientStateChanged(chrome::mojom::MagicanAmbientState state) override;
  void OnPreviewChanged(const std::string& theme_id) override;

  void Probe();
  void Install(bool admitted, bool is_picker);
  void SetTheme(gin::Arguments* arguments);
  void SetLook(gin::Arguments* arguments);
  void ApplyLook();
  void ApplyAmbientState();
  void PublishAppearance(gin::Arguments* arguments);
  void GetPreference(gin::Arguments* arguments);
  void ReplyWithPreference(v8::Global<v8::Function> callback,
                           const std::string& theme_id,
                           const std::string& auto_family);
  void SetPreference(gin::Arguments* arguments);
  void PickerCommand(gin::Arguments* arguments);
  void ApplyPickerTheme(gin::Arguments* arguments);
  void ReplyWithSaved(v8::Global<v8::Function> callback, bool saved);

  bool installed_ = false;
  std::string look_;
  std::optional<chrome::mojom::MagicanAmbientState> ambient_state_;
  mojo::Remote<chrome::mojom::MagicanTheme> remote_;
  mojo::Receiver<chrome::mojom::MagicanThemeObserver> preference_observer_{this};
  v8::Global<v8::Context> context_;
  base::WeakPtrFactory<ThemeBindings> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_RENDERER_MAGICAN_THEME_BINDINGS_H_
