// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/composer_bar_view.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/magican/common/composer_page_viewport.h"
#include "chrome/browser/magican/composer/composer_document.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/views/location_bar/composer_go_chrome.h"
#include "chrome/common/magican/composer.mojom.h"
#include "components/permissions/permission_request_manager.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "extensions/buildflags/buildflags.h"
#include "third_party/skia/include/core/SkColor.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "third_party/skia/include/core/SkRect.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/view_targeter.h"
#include "url/gurl.h"

#if BUILDFLAG(ENABLE_EXTENSIONS_CORE)
#include "extensions/browser/view_type_utils.h"
#endif

namespace magican {
namespace {

constexpr uint32_t kMaxHeight = 620;
constexpr uint32_t kMaxWidth = 900;
constexpr base::TimeDelta kRendererRecoveryInterval = base::Seconds(30);

}  // namespace

ComposerBarView::ComposerBarView(BrowserWindowInterface& browser,
                                 base::RepeatingCallback<void(bool)> ready,
                                 base::RepeatingCallback<uint32_t()> dock_room,
                                 base::RepeatingClosure show_page_info,
                                 base::RepeatingClosure toolbar_changed)
    : views::WebView(browser.GetProfile()),
      ready_(std::move(ready)),
      toolbar_changed_(std::move(toolbar_changed)) {
  page_viewport_ = std::make_unique<ComposerPageViewport>(
      browser.GetUnownedUserDataHost(),
      base::BindRepeating(
          [](base::WeakPtr<ComposerBarView> bar, BrowserWindowInterface* owner,
             content::WebContents& page) {
            return bar ? bar->PageBottomInset(*owner, page) : 0;
          },
          weak_factory_.GetWeakPtr(), base::Unretained(&browser)));
  SetVisible(false);
  SetPreferredSize(gfx::Size(0, kCollapsedHeight));
  SetAcceleratorHandling(views::WebContentsAcceleratorHandling::kEnabled);
  SetEventTargeter(std::make_unique<views::ViewTargeter>(this));
  auto* contents = GetWebContents(GURL(composer::kComposerUrl));
  contents->SetPageBaseBackgroundColor(SK_ColorTRANSPARENT);
#if BUILDFLAG(ENABLE_EXTENSIONS_CORE)
  // The dock is browser-owned UI, like Chromium's WebUI omnibox popup.
  // Speech recognition still goes through the ordinary microphone prompt.
  extensions::SetViewType(contents, extensions::mojom::ViewType::kComponent);
#endif
  permissions::PermissionRequestManager::CreateForWebContents(contents);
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
  composer::SetComposerToolbarCallbacks(
      *web_contents(),
      base::BindRepeating(&ComposerBarView::SetToolbarMode,
                          weak_factory_.GetWeakPtr()),
      base::BindRepeating(&ComposerBarView::SetAddressAnchor,
                          weak_factory_.GetWeakPtr()));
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

void ComposerBarView::SetRunsAttention(
    bool active,
    const startup::WorkspaceWindowSession* workspace_session) {
  if (auto* contents = web_contents()) {
    composer::SetFloorRunsAttention(*contents, active, workspace_session);
  }
}

bool ComposerBarView::SendGlance(uint32_t idea) {
  if (!GetVisible() || !web_contents() ||
      !composer::RequestComposerGlance(*web_contents(), idea)) {
    return false;
  }
  FocusEditor();
  return true;
}

void ComposerBarView::SetDisplayedRunPublisher(
    base::RepeatingCallback<void(const std::string&)> publish) {
  if (auto* contents = web_contents()) {
    composer::SetComposerDisplayedRunPublisher(*contents, std::move(publish));
  }
}

void ComposerBarView::SetToolbarMode(mojom::ComposerMode mode,
                                     mojom::ComposerMotion motion,
                                     bool can_glance) {
  if (mode_ == mode && motion_ == motion && can_glance_ == can_glance) {
    return;
  }
  if (mode == mojom::ComposerMode::kGo && mode_ != mode) {
    address_anchor_ = gfx::Rect();
  }
  mode_ = mode;
  motion_ = motion;
  can_glance_ = can_glance;
  toolbar_changed_.Run();
}

void ComposerBarView::SetAddressAnchor(mojom::ComposerDockRegionPtr anchor) {
  gfx::Rect next;
  if (anchor && anchor->x <= 32768 && anchor->y <= 32768 &&
      anchor->width <= 32768 && anchor->height <= 32768) {
    next = gfx::Rect(anchor->x, anchor->y, anchor->width, anchor->height);
    next.Intersect(GetLocalBounds());
  }
  if (next != address_anchor_) {
    address_anchor_ = next;
    toolbar_changed_.Run();
  }
}

bool ComposerBarView::FocusEditor() {
  if (!IsDrawn() || !web_contents()) {
    return false;
  }
  // The DOM can have an active element while the native first responder is
  // still another WebView. Synchronize both the Views and native focus paths.
  RequestFocus();
  if (auto* view = web_contents()->GetRenderWidgetHostView();
      view && !view->HasFocus()) {
    web_contents()->Focus();
  }
  return true;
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
  // Reload outside the WebContents notification. Keep the native fallback
  // until the replacement document completes the existing readiness handshake.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&ComposerBarView::RecoverRenderer,
                                weak_factory_.GetWeakPtr()));
}

void ComposerBarView::RecoverRenderer() {
  if (!web_contents() || !web_contents()->IsCrashed()) {
    return;
  }
  const base::TimeTicks now = base::TimeTicks::Now();
  if (!last_renderer_recovery_.is_null() &&
      now - last_renderer_recovery_ < kRendererRecoveryInterval) {
    return;
  }
  last_renderer_recovery_ = now;
  Load();
}

void ComposerBarView::ResizeForContent(uint32_t height) {
  const gfx::Size envelope(
      0,
      std::clamp(height, static_cast<uint32_t>(kCollapsedHeight), kMaxHeight));
  if (GetPreferredSize() != envelope) {
    VLOG(1) << "Dock Composer envelope height " << envelope.height();
    SetPreferredSize(envelope);
  }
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

int ComposerBarView::PageBottomInset(BrowserWindowInterface& browser,
                                     content::WebContents& page) const {
  auto* active = browser.GetActiveTabInterface();
  if (!IsDrawn() || mode_ != mojom::ComposerMode::kDo || !active ||
      active->GetContents() != &page) {
    return 0;
  }
  const gfx::Rect page_bounds = page.GetContainerBounds();
  const gfx::Rect overlay = GetBoundsInScreen();
  if (page_bounds.IsEmpty() || overlay.bottom() < page_bounds.bottom()) {
    return 0;
  }
  int inset = 0;
  for (auto region : content_regions_) {
    region.Intersect(GetLocalBounds());
    region.Offset(overlay.OffsetFromOrigin());
    region.Intersect(page_bounds);
    if (!region.IsEmpty()) {
      inset = std::max(inset, page_bounds.bottom() - region.y());
    }
  }
  return inset;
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
