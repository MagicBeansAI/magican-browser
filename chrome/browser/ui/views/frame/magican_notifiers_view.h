// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_FRAME_MAGICAN_NOTIFIERS_VIEW_H_
#define CHROME_BROWSER_UI_VIEWS_FRAME_MAGICAN_NOTIFIERS_VIEW_H_

#include <cstdint>
#include <optional>
#include <vector>

#include "base/callback_list.h"
#include "base/containers/span.h"
#include "base/memory/weak_ptr.h"
#include "chrome/common/magican/notifiers.mojom-forward.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/masked_targeter_delegate.h"

class SkPath;

namespace content {
class BrowserContext;
class NavigationHandle;
class NavigationThrottleRegistry;
class RenderFrameHost;
}  // namespace content

namespace magican {

void MaybeAddNotifiersNavigationThrottle(
    content::NavigationThrottleRegistry& registry);

void BindNotifiers(content::RenderFrameHost* frame,
                   mojo::PendingReceiver<mojom::NotifiersHost> receiver);

// The transparent overlay belongs to a browser window and does not participate
// in its layout. Only an admitted document can report its interactive regions.
class MagicanNotifiersView : public views::WebView,
                             public views::MaskedTargeterDelegate {
  METADATA_HEADER(MagicanNotifiersView, views::WebView)

 public:
  explicit MagicanNotifiersView(content::BrowserContext* context);
  ~MagicanNotifiersView() override;

  void Load();
  void SetPageArea(const gfx::Rect& page_area,
                   int window_height,
                   bool presentation);
  void InvalidatePage();
  bool CanBind(const content::RenderFrameHost& frame) const;
  uint32_t revision() const { return revision_; }
  mojom::NotifiersGeometryPtr GetGeometry() const;
  base::CallbackListSubscription ObserveGeometry(base::RepeatingClosure cb);
  bool SetHitRegions(const content::RenderFrameHost& frame,
                     uint32_t revision,
                     base::span<const gfx::Rect> regions);

 private:
  bool GetHitTestMask(SkPath* mask) const override;
  void DidStartNavigation(content::NavigationHandle* navigation) override;
  void DidFinishNavigation(content::NavigationHandle* navigation) override;
  void PrimaryMainFrameRenderProcessGone(
      base::TerminationStatus status) override;
  void ResetHitRegions();

  uint32_t revision_ = 0;
  bool presentation_ = false;
  int max_dropdown_height_ = 0;
  std::optional<int64_t> pending_navigation_;
  std::vector<gfx::Rect> hit_regions_;
  base::RepeatingClosureList geometry_observers_;
  base::WeakPtrFactory<MagicanNotifiersView> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_FRAME_MAGICAN_NOTIFIERS_VIEW_H_
