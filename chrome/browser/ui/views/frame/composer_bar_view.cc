// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/composer_bar_view.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "chrome/browser/magican/composer/composer_document.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/views/location_bar/composer_go_chrome.h"
#include "chrome/common/magican/composer.mojom.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/web_contents.h"
#include "third_party/skia/include/core/SkColor.h"
#include "third_party/skia/include/core/SkPath.h"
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
  if (reason != mojom::ComposerFocusReason::kDismiss) {
    RequestFocus();
  }
  return true;
}

void ComposerBarView::DidFinishNavigation(
    content::NavigationHandle* navigation) {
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

bool ComposerBarView::GetHitTestMask(SkPath* mask) const {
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
