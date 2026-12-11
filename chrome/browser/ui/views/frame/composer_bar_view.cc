// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/composer_bar_view.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/magican/composer/composer_document.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/views/location_bar/composer_go_chrome.h"
#include "chrome/common/magican/composer.mojom.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "third_party/skia/include/core/SkColor.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "third_party/skia/include/core/SkRect.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/view_targeter.h"
#include "url/gurl.h"

namespace magican {
namespace {

constexpr uint32_t kMaxHeight = 620;
constexpr uint32_t kMaxWidth = 900;

}  // namespace

ComposerBarView::ComposerBarView(BrowserWindowInterface& browser,
                                 base::RepeatingCallback<void(bool)> ready,
                                 base::RepeatingCallback<uint32_t()> dock_room,
                                 base::RepeatingClosure show_page_info)
    : views::WebView(browser.GetProfile()), ready_(std::move(ready)) {
  SetVisible(false);
  SetPreferredSize(gfx::Size(0, kCollapsedHeight));
  SetAcceleratorHandling(views::WebContentsAcceleratorHandling::kEnabled);
  SetEventTargeter(std::make_unique<views::ViewTargeter>(this));
  auto* contents = GetWebContents(GURL(composer::kComposerUrl));
  contents->SetPageBaseBackgroundColor(SK_ColorTRANSPARENT);
  composer::RegisterComposerContents(
      *contents, browser, ready_,
      base::BindRepeating(&ComposerBarView::ResizeForContent,
                          weak_factory_.GetWeakPtr()),
      base::BindRepeating(&ComposerBarView::SetContentWidth,
                          weak_factory_.GetWeakPtr()),
      base::BindRepeating(&ComposerBarView::SetContentRegions,
                          weak_factory_.GetWeakPtr()),
      std::move(dock_room),
      base::BindRepeating(&ComposerBarView::FocusEditor,
                          weak_factory_.GetWeakPtr()),
      std::move(show_page_info));
  composer::SetGoChrome(*web_contents(), composer::CreateGoChrome(*this));
}

ComposerBarView::~ComposerBarView() {
  if (web_contents()) {
    composer::SetGoChrome(*web_contents(), nullptr);
  }
}

void ComposerBarView::Load() {
  LoadInitialURL(GURL(composer::kComposerUrl));
}

bool ComposerBarView::SendFocus(mojom::ComposerFocusReason reason) {
  if (!GetVisible() || !web_contents() ||
      !composer::RequestComposerFocus(*web_contents(), reason)) {
    return false;
  }
  if (reason != mojom::ComposerFocusReason::kDismiss &&
      reason != mojom::ComposerFocusReason::kBlur) {
    FocusEditor();
  }
  return true;
}

void ComposerBarView::FocusEditor() {
  if (!IsDrawn() || !web_contents()) {
    return;
  }
  // The DOM can have an active element while the native first responder is
  // still another WebView. Synchronize both the Views and native focus paths.
  RequestFocus();
  if (auto* view = web_contents()->GetRenderWidgetHostView();
      view && !view->HasFocus()) {
    web_contents()->Focus();
  }
}

void ComposerBarView::OnWebContentsLostFocus(content::RenderWidgetHost*) {
  // Read the settled native focus after any in-flight responder transition.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&ComposerBarView::ReportBlurIfUnfocused,
                                weak_factory_.GetWeakPtr()));
}

void ComposerBarView::ReportBlurIfUnfocused() {
  if (!web_contents()) {
    return;
  }
  auto* view = web_contents()->GetRenderWidgetHostView();
  if (view && !view->HasFocus() &&
      !composer::IsComposerMenuShowing(*web_contents())) {
    SendFocus(mojom::ComposerFocusReason::kBlur);
  }
}

void ComposerBarView::DidFinishNavigation(
    content::NavigationHandle* navigation) {
  if (navigation->IsInPrimaryMainFrame() && navigation->HasCommitted() &&
      !navigation->IsSameDocument()) {
    content_regions_.clear();
  }
  if (navigation->IsInPrimaryMainFrame() && navigation->HasCommitted() &&
      (navigation->IsErrorPage() ||
       navigation->GetURL().GetWithoutRef() != GURL(composer::kComposerUrl))) {
    ready_.Run(false);
  }
}

bool ComposerBarView::HandleContextMenu(
    content::RenderFrameHost& frame,
    const content::ContextMenuParams& params) {
  return composer::HandleGoContextMenu(frame, params);
}

void ComposerBarView::PrimaryMainFrameRenderProcessGone(
    base::TerminationStatus status) {
  ready_.Run(false);
}

void ComposerBarView::ResizeForContent(uint32_t height) {
  SetPreferredSize(gfx::Size(
      0,
      std::clamp(height, static_cast<uint32_t>(kCollapsedHeight), kMaxHeight)));
}

void ComposerBarView::SetContentWidth(uint32_t width) {
  content_width_ = std::min(width, kMaxWidth);
}

void ComposerBarView::SetContentRegions(
    std::vector<mojom::ComposerDockRegionPtr> regions) {
  std::vector<gfx::Rect> next;
  for (const auto& region : regions) {
    constexpr uint32_t kCoordinateLimit = 32768;
    if (region->x < kCoordinateLimit && region->y < kCoordinateLimit &&
        region->width > 0 && region->width < kCoordinateLimit &&
        region->height > 0 && region->height < kCoordinateLimit) {
      next.emplace_back(region->x, region->y, region->width, region->height);
    }
  }
  content_regions_ = std::move(next);
}

bool ComposerBarView::GetHitTestMask(SkPath* mask) const {
  if (!content_regions_.empty()) {
    SkPathBuilder path;
    for (auto region : content_regions_) {
      region.Intersect(GetLocalBounds());
      if (!region.IsEmpty()) {
        path.addRect(SkRect::MakeXYWH(region.x(), region.y(), region.width(),
                                      region.height()));
      }
    }
    *mask = path.detach();
    return true;
  }
  // Keep the viewport wide enough for CSS width transitions. Only the
  // centered capsule intercepts hits in the overlay above the page.
  const int reported_width =
      content_width_ ? content_width_ : static_cast<int>(kMaxWidth);
  const int capsule_width = std::min(width(), reported_width);
  *mask = SkPath::Rect(SkRect::MakeXYWH((width() - capsule_width) / 2, 0,
                                        capsule_width, height()));
  return true;
}

BEGIN_METADATA(ComposerBarView)
END_METADATA

}  // namespace magican
