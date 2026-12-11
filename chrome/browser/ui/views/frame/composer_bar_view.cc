// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/composer_bar_view.h"

#include <algorithm>
#include <utility>

#include "base/functional/bind.h"
#include "chrome/browser/magican/composer/composer_document.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/views/location_bar/composer_go_chrome.h"
#include "chrome/common/magican/composer.mojom.h"
#include "content/public/browser/navigation_handle.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/gfx/geometry/size.h"
#include "url/gurl.h"

namespace magican {
namespace {

constexpr int kCollapsedHeight = 56;
constexpr uint32_t kMaxHeight = 620;

}  // namespace

ComposerBarView::ComposerBarView(BrowserWindowInterface& browser,
                                 base::RepeatingCallback<void(bool)> ready,
                                 base::RepeatingClosure show_page_info)
    : views::WebView(browser.GetProfile()), ready_(std::move(ready)) {
  SetVisible(false);
  SetPreferredSize(gfx::Size(0, kCollapsedHeight));
  SetAcceleratorHandling(views::WebContentsAcceleratorHandling::kEnabled);
  composer::RegisterComposerContents(
      *GetWebContents(GURL(composer::kComposerUrl)), browser, ready_,
      base::BindRepeating(&ComposerBarView::ResizeForContent,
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

BEGIN_METADATA(ComposerBarView)
END_METADATA

}  // namespace magican
