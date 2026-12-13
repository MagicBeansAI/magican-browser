// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#import "chrome/browser/magican/startup/vibedev_reduced_fade.h"

#import <AppKit/AppKit.h>

#include <algorithm>
#include <cstdint>
#include <optional>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/task/bind_post_task.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "components/viz/common/frame_sinks/copy_output_result.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "skia/ext/skia_utils_mac.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/native_ui_types.h"

@interface MagicanVibeDevFadeView : NSImageView
@end

@implementation MagicanVibeDevFadeView
- (NSView*)hitTest:(NSPoint)point {
  return nil;
}

- (BOOL)accessibilityIsIgnored {
  return YES;
}
@end

namespace magican::startup {
namespace {

constexpr auto kCopyTimeout = base::Milliseconds(200);
constexpr auto kNavigationTimeout = base::Seconds(5);
constexpr auto kPaintTimeout = base::Milliseconds(400);
constexpr int kMaxSnapshotSide = 2048;

class VibeDevReducedFade
    : public content::WebContentsObserver,
      public content::WebContentsUserData<VibeDevReducedFade> {
 public:
  ~VibeDevReducedFade() override { Reset(); }

  void Start(content::NavigationHandle& navigation,
             const WorkspaceWindowSession& session) {
    Reset();

    auto* tab = tabs::TabInterface::MaybeGetFromContents(web_contents());
    auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
    auto* source = web_contents()->GetPrimaryMainFrame();
    auto* view = web_contents()->GetRenderWidgetHostView();
    if (!window || !source || !view || !view->IsSurfaceAvailableForCopy()) {
      return;
    }
    window_ = window->GetWeakPtr();
    session_ = base::WrapRefCounted(&session);
    if (!HasCurrentOwner()) {
      Reset();
      return;
    }

    gfx::Size output_size = view->GetVisibleViewportSizeDevicePx();
    const int long_side = std::max(output_size.width(), output_size.height());
    if (long_side > kMaxSnapshotSide) {
      output_size = gfx::ScaleToFlooredSize(
          output_size, static_cast<float>(kMaxSnapshotSide) / long_side);
    }
    if (output_size.IsEmpty()) {
      Reset();
      return;
    }

    navigation_ = navigation.GetNavigationId();
    source_document_ = source->GetWeakDocumentPtr();
    inactive_ = window->RegisterDidBecomeInactive(
        base::BindRepeating([](VibeDevReducedFade* fade,
                               BrowserWindowInterface*) { fade->Reset(); },
                            base::Unretained(this)));
    deactivate_ = tab->RegisterWillDeactivate(base::BindRepeating(
        [](VibeDevReducedFade* fade, tabs::TabInterface*) { fade->Reset(); },
        base::Unretained(this)));
    detach_ = tab->RegisterWillDetach(base::BindRepeating(
        [](VibeDevReducedFade* fade, tabs::TabInterface*,
           tabs::TabInterface::DetachReason) { fade->Reset(); },
        base::Unretained(this)));

    // Stage one browser-owned image. It never leaves AppKit and never holds
    // navigation open. An unavailable or late frame drops the effect.
    timeout_.Start(FROM_HERE, kNavigationTimeout, this,
                   &VibeDevReducedFade::Reset);
    view->CopyFromSurfaceSecure(
        gfx::Rect(), output_size, kCopyTimeout,
        base::BindPostTaskToCurrentDefault(base::BindOnce(
            &VibeDevReducedFade::OnSnapshot, weak_factory_.GetWeakPtr())));
  }

 private:
  friend class content::WebContentsUserData<VibeDevReducedFade>;

  explicit VibeDevReducedFade(content::WebContents* contents)
      : WebContentsObserver(contents), WebContentsUserData(*contents) {}

  bool HasCurrentOwner() const {
    auto* tab = tabs::TabInterface::MaybeGetFromContents(web_contents());
    if (!window_ || !tab || !tab->IsActivated() ||
        tab->GetBrowserWindowInterface() != window_.get() ||
        !window_->IsActive() || !gfx::Animation::PrefersReducedMotion() ||
        web_contents()->GetVisibility() != content::Visibility::VISIBLE ||
        WorkspaceSessionForWindow(*window_) != session_) {
      return false;
    }
    auto* profile = window_->GetProfile();
    return profile->IsRegularProfile() &&
           !profile->GetPrefs()->GetBoolean(prefs::kDisableScreenshots);
  }

  void OnSnapshot(const content::CopyFromSurfaceResult& result) {
    const auto* source = source_document_.AsRenderFrameHostIfValid();
    if (!result.has_value() || !HasCurrentOwner() || !source ||
        source != web_contents()->GetPrimaryMainFrame()) {
      Reset();
      return;
    }
    snapshot_ = skia::SkBitmapToNSImage(result->bitmap);
  }

  void DidStartNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame() && !navigation->IsSameDocument() &&
        navigation_ != navigation->GetNavigationId()) {
      Reset();
    }
  }

  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (navigation_ != navigation->GetNavigationId()) {
      return;
    }
    navigation_.reset();
    weak_factory_.InvalidateWeakPtrs();
    if (!navigation->HasCommitted() || navigation->IsErrorPage() ||
        !snapshot_ || !HasCurrentOwner()) {
      Reset();
      return;
    }
    NSView* canvas = web_contents()->GetNativeView().GetNativeNSView();
    if (!canvas.window || NSIsEmptyRect(canvas.bounds)) {
      Reset();
      return;
    }
    // The visible frame still belongs to Studio. Keep the unseen destination
    // from receiving input until its surface is uncovered.
    input_block_.emplace(web_contents()->IgnoreInputEvents(std::nullopt));
    overlay_ = [[MagicanVibeDevFadeView alloc] initWithFrame:canvas.bounds];
    overlay_.image = snapshot_;
    snapshot_ = nil;
    overlay_.imageScaling = NSImageScaleAxesIndependently;
    overlay_.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [canvas addSubview:overlay_ positioned:NSWindowAbove relativeTo:nil];

    if (navigation->IsPrerenderedPageActivation() ||
        navigation->IsServedFromBackForwardCache()) {
      FadeToDestination();
      return;
    }
    // A blank or delayed destination has no first nonempty paint to wait for.
    timeout_.Start(FROM_HERE, kPaintTimeout, this,
                   &VibeDevReducedFade::FadeToDestination);
  }

  void DidFirstVisuallyNonEmptyPaint() override {
    if (overlay_ && !fading_) {
      FadeToDestination();
    }
  }

  void FadeToDestination() {
    if (!HasCurrentOwner()) {
      Reset();
      return;
    }
    fading_ = true;
    MagicanVibeDevFadeView* overlay = overlay_;
    [NSAnimationContext
        runAnimationGroup:^(NSAnimationContext* context) {
          context.duration = motion::kDurQuick.InSecondsF();
          overlay.animator.alphaValue = 0;
        }
        completionHandler:nil];
    timeout_.Start(FROM_HERE, motion::kDurQuick, this,
                   &VibeDevReducedFade::Reset);
  }

  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility != content::Visibility::VISIBLE) {
      Reset();
    }
  }

  void PrimaryMainFrameRenderProcessGone(
      base::TerminationStatus status) override {
    Reset();
  }

  void WebContentsDestroyed() override { Reset(); }

  void Reset() {
    timeout_.Stop();
    weak_factory_.InvalidateWeakPtrs();
    [overlay_ removeFromSuperview];
    overlay_.image = nil;
    overlay_ = nil;
    input_block_.reset();
    snapshot_ = nil;
    fading_ = false;
    source_document_ = content::WeakDocumentPtr();
    navigation_.reset();
    detach_ = {};
    deactivate_ = {};
    inactive_ = {};
    session_.reset();
    window_.reset();
  }

  base::WeakPtr<BrowserWindowInterface> window_;
  scoped_refptr<const WorkspaceWindowSession> session_;
  content::WeakDocumentPtr source_document_;
  std::optional<int64_t> navigation_;
  std::optional<content::WebContents::ScopedIgnoreInputEvents> input_block_;
  base::CallbackListSubscription inactive_;
  base::CallbackListSubscription deactivate_;
  base::CallbackListSubscription detach_;
  NSImage* __strong snapshot_ = nil;
  MagicanVibeDevFadeView* __strong overlay_ = nil;
  bool fading_ = false;
  base::OneShotTimer timeout_;
  base::WeakPtrFactory<VibeDevReducedFade> weak_factory_{this};

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(VibeDevReducedFade);

}  // namespace

void MaybeStartVibeDevReducedFade(content::NavigationHandle& navigation,
                                  const WorkspaceWindowSession& session) {
  if (!gfx::Animation::PrefersReducedMotion()) {
    return;
  }
  VibeDevReducedFade::GetOrCreateForWebContents(navigation.GetWebContents())
      ->Start(navigation, session);
}

}  // namespace magican::startup
