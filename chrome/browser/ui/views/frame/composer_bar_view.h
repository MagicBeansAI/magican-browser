// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_FRAME_COMPOSER_BAR_VIEW_H_
#define CHROME_BROWSER_UI_VIEWS_FRAME_COMPOSER_BAR_VIEW_H_

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "chrome/common/magican/composer.mojom.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/masked_targeter_delegate.h"

class BrowserWindowInterface;

namespace magican::startup {
class WorkspaceWindowSession;
}  // namespace magican::startup

namespace magican {

class ComposerPageViewport;

class ComposerBarView : public views::WebView,
                        public views::MaskedTargeterDelegate {
  METADATA_HEADER(ComposerBarView, views::WebView)

 public:
  static constexpr int kCollapsedHeight = 56;

  ComposerBarView(BrowserWindowInterface& browser,
                  base::RepeatingCallback<void(bool)> ready,
                  base::RepeatingCallback<uint32_t()> dock_room,
                  base::RepeatingClosure show_page_info,
                  base::RepeatingClosure toolbar_changed);
  ~ComposerBarView() override;

  void SetDisplayedRunPublisher(
      base::RepeatingCallback<void(const std::string&)> publish);

  void Load();
  bool SendFocus(mojom::ComposerFocusReason reason);
  bool SendGlance(uint32_t idea);
  void SetRunsAttention(
      bool active,
      const startup::WorkspaceWindowSession* workspace_session);
  bool is_go() const { return mode_ == mojom::ComposerMode::kGo; }
  bool shows_identity_above() const {
    return mode_ == mojom::ComposerMode::kDo ||
           mode_ == mojom::ComposerMode::kTeach ||
           mode_ == mojom::ComposerMode::kDev;
  }
  bool can_glance() const { return can_glance_; }
  mojom::ComposerMotion motion() const { return motion_; }
  const gfx::Rect& address_anchor() const { return address_anchor_; }

 private:
  int PageBottomInset(BrowserWindowInterface& browser,
                      content::WebContents& page) const;
  bool GetHitTestMask(SkPath* mask) const override;
  bool HandleContextMenu(content::RenderFrameHost& frame,
                         const content::ContextMenuParams& params) override;
  void DidFinishNavigation(content::NavigationHandle* navigation) override;
  void OnWebContentsLostFocus(content::RenderWidgetHost*) override;
  void PrimaryMainFrameRenderProcessGone(
      base::TerminationStatus status) override;
  void RecoverRenderer();
  void ResizeForContent(uint32_t height);
  void SetContentWidth(uint32_t width);
  void SetContentRegions(std::vector<mojom::ComposerDockRegionPtr> regions);
  bool FocusEditor();
  void ReportBlurIfUnfocused();
  void SetToolbarMode(mojom::ComposerMode mode,
                      mojom::ComposerMotion motion,
                      bool can_glance);
  void SetAddressAnchor(mojom::ComposerDockRegionPtr anchor);

  int content_width_ = 0;
  std::vector<gfx::Rect> content_regions_;
  mojom::ComposerMode mode_ = mojom::ComposerMode::kGo;
  mojom::ComposerMotion motion_ = mojom::ComposerMotion::kStill;
  bool can_glance_ = false;
  gfx::Rect address_anchor_;
  base::TimeTicks last_renderer_recovery_;
  base::RepeatingCallback<void(bool)> ready_;
  base::RepeatingClosure toolbar_changed_;
  std::unique_ptr<ComposerPageViewport> page_viewport_;
  base::WeakPtrFactory<ComposerBarView> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_FRAME_COMPOSER_BAR_VIEW_H_
