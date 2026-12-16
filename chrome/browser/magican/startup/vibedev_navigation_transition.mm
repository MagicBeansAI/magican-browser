// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#import "chrome/browser/magican/startup/vibedev_navigation_transition.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

#include "base/apple/scoped_cftyperef.h"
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
#include "content/public/browser/commit_deferring_condition.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "net/base/net_errors.h"
#include "skia/ext/skia_utils_mac.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/mac/coordinate_conversion.h"
#include "ui/gfx/native_ui_types.h"

@interface MagicanVibeDevTransitionView : NSImageView
@end

@implementation MagicanVibeDevTransitionView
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
constexpr auto kMaxFadeCommitWait = base::Milliseconds(64);
constexpr auto kNavigationTimeout = base::Seconds(5);
constexpr auto kPaintTimeout = base::Milliseconds(400);
constexpr auto kRevealDuration = base::Milliseconds(450);
constexpr int kMaxSnapshotSide = 2048;

base::apple::ScopedCFTypeRef<CGMutablePathRef> RevealMaskPath(
    CGRect bounds,
    CGPoint center,
    CGFloat radius,
    bool reveal_destination) {
  base::apple::ScopedCFTypeRef<CGMutablePathRef> path(CGPathCreateMutable());
  if (reveal_destination) {
    CGPathAddRect(path.get(), nullptr, bounds);
  }
  CGPathAddEllipseInRect(
      path.get(), nullptr,
      CGRectMake(center.x - radius, center.y - radius, radius * 2, radius * 2));
  return path;
}

// Studio uses a cross-fade for OS Reduce Motion. An explicit Still
// preference skips even the snapshot and never delays navigation.
motion::Level StudioMotion(const PrefService* prefs) {
  const auto* pref = prefs->FindPreference(theme::kThemeMotionPref);
  const auto level = motion::MotionLevelFor(prefs);
  if (level == motion::Level::kStill && pref && !pref->IsDefaultValue()) {
    return level;
  }
  return gfx::Animation::PrefersReducedMotion() ? motion::Level::kCalm : level;
}

class VibeDevNavigationTransition
    : public content::WebContentsObserver,
      public content::WebContentsUserData<VibeDevNavigationTransition> {
 public:
  ~VibeDevNavigationTransition() override { Reset(); }

  void Start(content::NavigationHandle& navigation,
             const WorkspaceWindowSession& session,
             std::optional<gfx::Point> mode_pill,
             std::optional<int> return_entry = std::nullopt) {
    Reset();
    auto* tab = tabs::TabInterface::MaybeGetFromContents(web_contents());
    auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
    auto* source = web_contents()->GetPrimaryMainFrame();
    auto* view = web_contents()->GetRenderWidgetHostView();
    if (!window || !source || !view || !view->IsSurfaceAvailableForCopy()) {
      return;
    }
    const auto level = StudioMotion(window->GetProfile()->GetPrefs());
    if (level == motion::Level::kStill ||
        (level == motion::Level::kFull && !mode_pill)) {
      return;
    }
    reduced_motion_ = level == motion::Level::kCalm;
    mode_pill_ = mode_pill;
    return_entry_ = return_entry;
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
        base::BindRepeating([](VibeDevNavigationTransition* fade,
                               BrowserWindowInterface*) { fade->Reset(); },
                            base::Unretained(this)));
    deactivate_ = tab->RegisterWillDeactivate(
        base::BindRepeating([](VibeDevNavigationTransition* fade,
                               tabs::TabInterface*) { fade->Reset(); },
                            base::Unretained(this)));
    detach_ = tab->RegisterWillDetach(base::BindRepeating(
        [](VibeDevNavigationTransition* fade, tabs::TabInterface*,
           tabs::TabInterface::DetachReason) { fade->Reset(); },
        base::Unretained(this)));

    // Stage one browser-owned image. A fast reduced-motion commit may wait
    // briefly for this copy. Other navigations keep their normal timing.
    timeout_.Start(FROM_HERE, kNavigationTimeout, this,
                   &VibeDevNavigationTransition::Reset);
    view->CopyFromSurfaceSecure(
        gfx::Rect(), output_size, kCopyTimeout,
        base::BindPostTaskToCurrentDefault(
            base::BindOnce(&VibeDevNavigationTransition::OnSnapshot,
                           weak_factory_.GetWeakPtr())));
  }

  bool IsWaitingForReducedSnapshot(content::NavigationHandle& navigation) const {
    return reduced_motion_ && !snapshot_ && !resume_commit_ &&
           navigation_ == navigation.GetNavigationId() &&
           navigation.GetNetErrorCode() == net::OK && HasCurrentOwner() &&
           source_document_.AsRenderFrameHostIfValid() ==
               web_contents()->GetPrimaryMainFrame();
  }

  bool WaitForReducedSnapshot(content::NavigationHandle& navigation,
                              base::OnceClosure resume) {
    if (!IsWaitingForReducedSnapshot(navigation)) {
      return false;
    }
    // Never complete reentrantly from snapshot or teardown. The navigation's
    // own weak continuation is harmless after cancellation.
    resume_commit_ = base::BindPostTaskToCurrentDefault(std::move(resume));
    commit_wait_.Start(FROM_HERE, kMaxFadeCommitWait, this,
                       &VibeDevNavigationTransition::Reset);
    return true;
  }

 private:
  friend class content::WebContentsUserData<VibeDevNavigationTransition>;

  explicit VibeDevNavigationTransition(content::WebContents* contents)
      : WebContentsObserver(contents), WebContentsUserData(*contents) {}

  bool HasCurrentOwner() const {
    auto* tab = tabs::TabInterface::MaybeGetFromContents(web_contents());
    if (!window_ || !tab || !tab->IsActivated() ||
        tab->GetBrowserWindowInterface() != window_.get() ||
        !window_->IsActive() ||
        web_contents()->GetVisibility() != content::Visibility::VISIBLE ||
        WorkspaceSessionForWindow(*window_) != session_) {
      return false;
    }
    auto* profile = window_->GetProfile();
    const auto expected =
        reduced_motion_ ? motion::Level::kCalm : motion::Level::kFull;
    return profile->IsRegularProfile() &&
           StudioMotion(profile->GetPrefs()) == expected &&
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
    ReleaseCommit();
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
        !snapshot_ || !HasCurrentOwner() || !MatchesReturnEntry()) {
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
    overlay_ =
        [[MagicanVibeDevTransitionView alloc] initWithFrame:canvas.bounds];
    if (!reduced_motion_) {
      overlay_.wantsLayer = YES;
    }
    overlay_.image = snapshot_;
    snapshot_ = nil;
    overlay_.imageScaling = NSImageScaleAxesIndependently;
    overlay_.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [canvas addSubview:overlay_ positioned:NSWindowAbove relativeTo:nil];

    if (navigation->IsPrerenderedPageActivation() ||
        navigation->IsServedFromBackForwardCache()) {
      AnimateToDestination();
      return;
    }
    // A blank or delayed destination has no first nonempty paint to wait for.
    timeout_.Start(FROM_HERE, kPaintTimeout, this,
                   &VibeDevNavigationTransition::AnimateToDestination);
  }

  bool MatchesReturnEntry() const {
    if (!return_entry_) {
      return true;
    }
    const auto* entry = web_contents()->GetController().GetLastCommittedEntry();
    return entry && entry->GetUniqueID() == *return_entry_;
  }

  void DidFirstVisuallyNonEmptyPaint() override {
    if (overlay_ && !animating_) {
      AnimateToDestination();
    }
  }

  void AnimateToDestination() {
    if (!HasCurrentOwner()) {
      Reset();
      return;
    }
    animating_ = true;
    if (!reduced_motion_) {
      RadialReveal();
      return;
    }
    MagicanVibeDevTransitionView* overlay = overlay_;
    [NSAnimationContext
        runAnimationGroup:^(NSAnimationContext* context) {
          context.duration = motion::kDurQuick.InSecondsF();
          overlay.animator.alphaValue = 0;
        }
        completionHandler:nil];
    timeout_.Start(FROM_HERE, motion::kDurQuick, this,
                   &VibeDevNavigationTransition::Reset);
  }

  void RadialReveal() {
    CALayer* layer = overlay_.layer;
    if (!layer || !overlay_.window || !mode_pill_) {
      Reset();
      return;
    }
    const NSPoint in_window = [overlay_.window
        convertPointFromScreen:gfx::ScreenPointToNSPoint(*mode_pill_)];
    const NSPoint in_view = [overlay_ convertPoint:in_window fromView:nil];
    const CGPoint center = [overlay_ convertPointToLayer:in_view];
    const CGRect bounds = layer.bounds;
    const CGFloat far_x = std::max(std::abs(center.x - CGRectGetMinX(bounds)),
                                   std::abs(center.x - CGRectGetMaxX(bounds)));
    const CGFloat far_y = std::max(std::abs(center.y - CGRectGetMinY(bounds)),
                                   std::abs(center.y - CGRectGetMaxY(bounds)));
    const CGFloat full_radius = std::hypot(far_x, far_y) + 1;
    const bool reveal_destination = !return_entry_;
    const auto contracted =
        RevealMaskPath(bounds, center, 0.01, reveal_destination);
    const auto expanded =
        RevealMaskPath(bounds, center, full_radius, reveal_destination);
    const CGPathRef start =
        reveal_destination ? contracted.get() : expanded.get();
    const CGPathRef end =
        reveal_destination ? expanded.get() : contracted.get();

    // On Go the expanding hole reveals the new page. On Back the outgoing
    // page itself contracts over Studio.
    CAShapeLayer* mask = [CAShapeLayer layer];
    mask.frame = bounds;
    mask.bounds = bounds;
    mask.fillRule = kCAFillRuleEvenOdd;
    mask.path = end;
    CABasicAnimation* reveal = [CABasicAnimation animationWithKeyPath:@"path"];
    reveal.fromValue = (__bridge id)start;
    reveal.toValue = (__bridge id)end;
    reveal.timingFunction = [CAMediaTimingFunction
        functionWithName:kCAMediaTimingFunctionEaseInEaseOut];
    reveal.duration = kRevealDuration.InSecondsF();
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    layer.mask = mask;
    [mask addAnimation:reveal forKey:@"studioNavigationReveal"];
    [CATransaction commit];
    timeout_.Start(FROM_HERE, kRevealDuration, this,
                   &VibeDevNavigationTransition::Reset);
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

  void ReleaseCommit() {
    commit_wait_.Stop();
    if (resume_commit_) {
      std::move(resume_commit_).Run();
    }
  }

  void Reset() {
    timeout_.Stop();
    weak_factory_.InvalidateWeakPtrs();
    [overlay_ removeFromSuperview];
    overlay_.image = nil;
    overlay_ = nil;
    input_block_.reset();
    snapshot_ = nil;
    mode_pill_.reset();
    return_entry_.reset();
    reduced_motion_ = false;
    animating_ = false;
    source_document_ = content::WeakDocumentPtr();
    navigation_.reset();
    detach_ = {};
    deactivate_ = {};
    inactive_ = {};
    session_.reset();
    window_.reset();
    ReleaseCommit();
  }

  base::WeakPtr<BrowserWindowInterface> window_;
  scoped_refptr<const WorkspaceWindowSession> session_;
  content::WeakDocumentPtr source_document_;
  std::optional<int64_t> navigation_;
  std::optional<gfx::Point> mode_pill_;
  std::optional<int> return_entry_;
  std::optional<content::WebContents::ScopedIgnoreInputEvents> input_block_;
  base::CallbackListSubscription inactive_;
  base::CallbackListSubscription deactivate_;
  base::CallbackListSubscription detach_;
  NSImage* __strong snapshot_ = nil;
  MagicanVibeDevTransitionView* __strong overlay_ = nil;
  bool reduced_motion_ = false;
  bool animating_ = false;
  base::OneShotTimer timeout_;
  base::OneShotTimer commit_wait_;
  base::OnceClosure resume_commit_;
  base::WeakPtrFactory<VibeDevNavigationTransition> weak_factory_{this};

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(VibeDevNavigationTransition);

class VibeDevFadeCommitCondition : public content::CommitDeferringCondition {
 public:
  explicit VibeDevFadeCommitCondition(content::NavigationHandle& navigation)
      : CommitDeferringCondition(navigation) {}

  Result WillCommitNavigation(base::OnceClosure resume) override {
    auto& navigation = GetNavigationHandle();
    auto* transition = VibeDevNavigationTransition::FromWebContents(
        navigation.GetWebContents());
    return transition && transition->WaitForReducedSnapshot(navigation,
                                                            std::move(resume))
               ? Result::kDefer
               : Result::kProceed;
  }

  const char* TraceEventName() const override {
    return "VibeDevFadeCommitCondition";
  }
};

}  // namespace

std::unique_ptr<content::CommitDeferringCondition>
MaybeCreateVibeDevFadeCommitCondition(content::NavigationHandle& navigation) {
  auto* transition =
      VibeDevNavigationTransition::FromWebContents(navigation.GetWebContents());
  if (!transition || !transition->IsWaitingForReducedSnapshot(navigation)) {
    return nullptr;
  }
  return std::make_unique<VibeDevFadeCommitCondition>(navigation);
}

void MaybeStartVibeDevNavigationTransition(
    content::NavigationHandle& navigation,
    const WorkspaceWindowSession& session,
    std::optional<gfx::Point> mode_pill) {
  VibeDevNavigationTransition::GetOrCreateForWebContents(
      navigation.GetWebContents())
      ->Start(navigation, session, mode_pill);
}

void MaybeStartVibeDevReturnTransition(content::NavigationHandle& navigation,
                                       const WorkspaceWindowSession& session,
                                       std::optional<gfx::Point> mode_pill,
                                       int studio_entry) {
  VibeDevNavigationTransition::GetOrCreateForWebContents(
      navigation.GetWebContents())
      ->Start(navigation, session, mode_pill, studio_entry);
}

}  // namespace magican::startup
