// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_FRAME_COMPOSER_BAR_VIEW_H_
#define CHROME_BROWSER_UI_VIEWS_FRAME_COMPOSER_BAR_VIEW_H_

#include <cstdint>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "chrome/common/magican/composer.mojom-forward.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/masked_targeter_delegate.h"

class BrowserWindowInterface;

namespace magican {

class ComposerBarView : public views::WebView,
                        public views::MaskedTargeterDelegate {
  METADATA_HEADER(ComposerBarView, views::WebView)

 public:
  static constexpr int kCollapsedHeight = 56;

  ComposerBarView(BrowserWindowInterface& browser,
                  base::RepeatingCallback<void(bool)> ready,
                  base::RepeatingCallback<uint32_t()> dock_room,
                  base::RepeatingClosure show_page_info);
  ~ComposerBarView() override;

  void Load();
  bool SendFocus(mojom::ComposerFocusReason reason);

 private:
  bool GetHitTestMask(SkPath* mask) const override;
  bool HandleContextMenu(content::RenderFrameHost& frame,
                         const content::ContextMenuParams& params) override;
  void DidFinishNavigation(content::NavigationHandle* navigation) override;
  void OnWebContentsLostFocus(content::RenderWidgetHost*) override;
  void PrimaryMainFrameRenderProcessGone(
      base::TerminationStatus status) override;
  void ResizeForContent(uint32_t height);
  void SetContentWidth(uint32_t width);
  void SetContentRegions(std::vector<mojom::ComposerDockRegionPtr> regions);
  void FocusEditor();
  void ReportBlurIfUnfocused();

  int content_width_ = 0;
  std::vector<gfx::Rect> content_regions_;
  base::RepeatingCallback<void(bool)> ready_;
  base::WeakPtrFactory<ComposerBarView> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_FRAME_COMPOSER_BAR_VIEW_H_
