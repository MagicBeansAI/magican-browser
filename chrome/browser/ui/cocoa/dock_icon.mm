// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#import "chrome/browser/ui/cocoa/dock_icon.h"

#include <AppKit/AppKit.h>
#include <stdint.h>

#include <algorithm>
#include <cmath>

#include "base/apple/bundle_locations.h"
#include "base/apple/foundation_util.h"
#include "base/check_op.h"
#include "base/memory/ref_counted_memory.h"
#include "base/time/time.h"
#include "chrome/browser/ui/cocoa/dock_attention.h"
#include "content/public/browser/browser_thread.h"
#include "ui/gfx/scoped_ns_graphics_context_save_gstate_mac.h"

#include "chrome/grit/chrome_unscaled_resources.h"
#include "ui/base/resource/resource_bundle.h"

using content::BrowserThread;

namespace {

NSString* const kIconAppearanceConfigurationDidChangeNotification =
    @"NSWorkspaceIconAppearanceConfigurationDidChangeNotification";

// The fraction of the size of the dock icon that the badge is.
constexpr CGFloat kBadgeFraction = 0.375;
constexpr CGFloat kBadgeMargin = 4;
constexpr CGFloat kBadgeStrokeWidth = 6;

constexpr struct {
  CGFloat offset, radius, opacity;
} kBadgeShadows[] = {
    {0, 2, 0.14},
    {2, 2, 0.12},
    {1, 3, 0.2},
};


constexpr CGFloat kDockCycleSeconds = 1.2;
constexpr NSTimeInterval kDockBounceCapSeconds = 30;
constexpr CGFloat kGroupScale = 0.8046875;
constexpr CGFloat kGroupOrigin = 100;

// cubic-bezier(0.42, 0, 0.58, 1), the ease between the dock keyframes.
CGFloat EaseInOut(CGFloat x) {
  const CGFloat x1 = 0.42;
  const CGFloat x2 = 0.58;
  CGFloat t = x;
  for (int i = 0; i < 8; ++i) {
    const CGFloat u = 1 - t;
    const CGFloat xt = 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t;
    const CGFloat dx =
        3 * u * u * x1 + 6 * u * t * (x2 - x1) + 3 * t * t * (1 - x2);
    if (dx < 0.000001) {
      break;
    }
    t -= (xt - x) / dx;
    t = std::clamp(t, static_cast<CGFloat>(0), static_cast<CGFloat>(1));
  }
  const CGFloat u = 1 - t;
  return 3 * u * t * t + t * t * t;
}

CGFloat Ramp(CGFloat t, CGFloat start, CGFloat end) {
  if (t <= start) {
    return 0;
  }
  if (t >= end) {
    return 1;
  }
  return EaseInOut((t - start) / (end - start));
}

// Rest at the ends, 1.1 at 18% of the 1.2 s cycle, back to rest by 60%.
CGFloat OrbScale(CGFloat phase) {
  if (phase < 0.18) {
    return 1 + 0.1 * Ramp(phase, 0, 0.18);
  }
  if (phase < 0.60) {
    return 1.1 - 0.1 * Ramp(phase, 0.18, 0.60);
  }
  return 1;
}

struct LinePose {
  CGFloat travel;
  CGFloat opacity;
};

// Flick out by 30%, back and dim to 0.35 at 55%, opaque again at 80%.
LinePose PoseForLine(CGFloat phase) {
  if (phase < 0.12) {
    return {0, 1};
  }
  if (phase < 0.30) {
    return {Ramp(phase, 0.12, 0.30), 1};
  }
  if (phase < 0.55) {
    const CGFloat ramp = Ramp(phase, 0.30, 0.55);
    return {1 - ramp, 1 - 0.65 * ramp};
  }
  if (phase < 0.80) {
    return {0, 0.35 + 0.65 * Ramp(phase, 0.55, 0.80)};
  }
  return {0, 1};
}

CGFloat CyclePhase(NSTimeInterval elapsed, NSTimeInterval delay) {
  if (elapsed < delay) {
    return 0;
  }
  return std::fmod(elapsed - delay, kDockCycleSeconds) / kDockCycleSeconds;
}

NSImage* DockLayerImage(int resource_id) {
  if (!ui::ResourceBundle::HasSharedInstance()) {
    return nil;
  }
  scoped_refptr<base::RefCountedMemory> bytes =
      ui::ResourceBundle::GetSharedInstance().LoadDataResourceBytes(
          resource_id);
  if (!bytes || bytes->size() == 0) {
    return nil;
  }
  NSData* data = [[NSData alloc] initWithBytes:bytes->front()
                                        length:bytes->size()];
  return [[NSImage alloc] initWithData:data];
}

}  // namespace

// A view that draws our dock tile.
@interface DockTileView : NSView

// Indicates how many downloads are in progress.
@property(nonatomic) int downloads;

// Indicates whether the progress indicator should be in an indeterminate state
// or not.
@property(nonatomic) BOOL indeterminate;

// Indicates the amount of progress made of the download. Ranges from [0..1].
@property(nonatomic) float progress;

// Monotonic start time for the bounce cycle. Null when the resting icon
// is drawn.
@property(nonatomic) base::TimeTicks bounceStart;

// The attention request is still pending, but reduced motion requires the
// approved static tile instead of the inner orb and line cycle.
@property(nonatomic) BOOL attentionStillPose;

// Set only while the corresponding informational Dock request is outstanding.
@property(nonatomic) BOOL attentionRequestActive;

// The launch cycle is independent of an informational attention request.
@property(nonatomic) BOOL launchBounceActive;

@end

@implementation DockTileView

@synthesize downloads = _downloads;
@synthesize indeterminate = _indeterminate;
@synthesize progress = _progress;

- (void)drawRect:(NSRect)dirtyRect {
  // This needs to draw the current app icon, whether it's using the default
  // icon shipped or a custom icon.
  //
  // -[NSWorkspace iconForFile:] works, but it's NSString path-based, and APIs
  // that use those tend to be on the deprecation chopping block.
  //
  // The NSURLEffectiveIconKey resource value works, but it has an error path
  // that needs to be handled.
  //
  // -[NSApplication applicationIconImage] used to fail to return a custom icon
  // if set, which was fixed a while ago, but it returns an NSImage with a
  // single image rep, 32 pixels wide, which isn't good enough for detail work.
  //
  // Therefore, use [NSImage imageNamed:NSImageNameApplicationIcon].

  if (![self drawMovingMark]) {
    NSImage* appIcon = [NSImage imageNamed:NSImageNameApplicationIcon];
    [appIcon drawInRect:self.bounds
               fromRect:NSZeroRect
              operation:NSCompositingOperationSourceOver
               fraction:1.0];
  }

  if (_downloads == 0) {
    return;
  }

  const CGFloat badgeSize = NSWidth(self.bounds) * kBadgeFraction;
  const NSRect badgeRect =
      NSMakeRect(NSMaxX(self.bounds) - badgeSize - kBadgeMargin, kBadgeMargin,
                 badgeSize, badgeSize);
  const CGFloat badgeRadius = badgeSize / 2;
  const NSPoint badgeCenter = NSMakePoint(NSMidX(badgeRect), NSMidY(badgeRect));

  NSBezierPath* backgroundPath =
      [NSBezierPath bezierPathWithOvalInRect:badgeRect];
  [NSColor.clearColor setFill];

  NSShadow* shadow = [[NSShadow alloc] init];
  shadow.shadowColor = NSColor.blackColor;
  for (const auto shadowProps : kBadgeShadows) {
    gfx::ScopedNSGraphicsContextSaveGState scopedGState;
    shadow.shadowOffset = NSMakeSize(0, -shadowProps.offset);
    shadow.shadowBlurRadius = shadowProps.radius;
    [[NSColor colorWithCalibratedWhite:0 alpha:shadowProps.opacity] setFill];
    [shadow set];
    [backgroundPath fill];
  }

  [[NSColor colorWithCalibratedRed:0xec / 255.0
                             green:0xf3 / 255.0
                              blue:0xfe / 255.0
                             alpha:1] setFill];
  [backgroundPath fill];

  // Stroke
  if (!_indeterminate) {
    NSBezierPath* strokePath;
    if (_progress >= 1.0) {
      strokePath = [NSBezierPath bezierPathWithOvalInRect:badgeRect];
    } else {
      CGFloat endAngle = 90.0 - 360.0 * _progress;
      if (endAngle < 0.0) {
        endAngle += 360.0;
      }
      strokePath = [NSBezierPath bezierPath];
      [strokePath
          appendBezierPathWithArcWithCenter:badgeCenter
                                     radius:badgeRadius - kBadgeStrokeWidth / 2
                                 startAngle:90.0
                                   endAngle:endAngle
                                  clockwise:YES];
    }
    [strokePath setLineWidth:kBadgeStrokeWidth];
    // This color is GoogleBlue600, which matches the stroke color for the
    // progress ring of the download toolbar icon in a light theme.
    [[NSColor colorWithSRGBRed:0x1a / 255.0
                         green:0x73 / 255.0
                          blue:0xe8 / 255.0
                         alpha:1] setStroke];
    [strokePath stroke];
  }

  // Download count
  NSNumberFormatter* formatter = [[NSNumberFormatter alloc] init];
  NSString* countString = [formatter stringFromNumber:@(_downloads)];

  CGFloat countFontSize = 24;
  NSSize countSize = NSZeroSize;
  NSAttributedString* countAttrString = nil;
  while (true) {
    NSFont* countFont = [NSFont systemFontOfSize:countFontSize
                                          weight:NSFontWeightMedium];

    // This will generally be plain Helvetica.
    if (!countFont) {
      countFont = [NSFont userFontOfSize:countFontSize];
    }

    // Continued failure would generate an NSException.
    if (!countFont) {
      break;
    }

    countAttrString = [[NSAttributedString alloc]
        initWithString:countString
            attributes:@{
              NSForegroundColorAttributeName :
                  [NSColor colorWithCalibratedWhite:0 alpha:0.65],
              NSFontAttributeName : countFont,
            }];
    countSize = [countAttrString size];
    if (countSize.width > (badgeRadius - kBadgeStrokeWidth) * 1.5) {
      countFontSize -= 1.0;
    } else {
      break;
    }
  }

  NSPoint countOrigin = badgeCenter;
  countOrigin.x -= countSize.width / 2;
  countOrigin.y -= countSize.height / 2;

  [countAttrString drawAtPoint:countOrigin];
}


- (BOOL)drawMovingMark {
  const BOOL reduce_motion =
      NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
  if (_bounceStart.is_null() && !_attentionStillPose) {
    return NO;
  }
  static NSImage* star;
  static NSImage* orb;
  static NSImage* line1;
  static NSImage* line2;
  static NSImage* line3;
  if (!star || !orb || !line1 || !line2 || !line3) {
    star = DockLayerImage(IDR_MAGICAN_DOCK_STAR);
    orb = DockLayerImage(IDR_MAGICAN_DOCK_ORB);
    line1 = DockLayerImage(IDR_MAGICAN_DOCK_LINE_1);
    line2 = DockLayerImage(IDR_MAGICAN_DOCK_LINE_2);
    line3 = DockLayerImage(IDR_MAGICAN_DOCK_LINE_3);
    if (!star || !orb || !line1 || !line2 || !line3) {
      return NO;
    }
  }

  const NSRect bounds = self.bounds;
  const CGFloat side = std::min(NSWidth(bounds), NSHeight(bounds));
  const CGFloat unit = side / 1024.0;
  const CGFloat origin_x = (NSWidth(bounds) - side) / 2;
  const CGFloat origin_y = (NSHeight(bounds) - side) / 2;
  auto box = [&](CGFloat x, CGFloat y, CGFloat w, CGFloat h) {
    return NSMakeRect(origin_x + x * unit, origin_y + (1024 - (y + h)) * unit,
                      w * unit, h * unit);
  };
  const NSRect tile = box(100, 100, 824, 824);
  NSBezierPath* tile_path = [NSBezierPath bezierPathWithRoundedRect:tile
                                                            xRadius:185 * unit
                                                            yRadius:185 * unit];
  {
    gfx::ScopedNSGraphicsContextSaveGState scoped_shadow;
    NSShadow* shadow = [[NSShadow alloc] init];
    shadow.shadowOffset = NSMakeSize(0, -12 * unit);
    shadow.shadowBlurRadius = 14 * unit;
    shadow.shadowColor = [NSColor colorWithCalibratedWhite:0 alpha:0.28];
    [shadow set];
    [[NSColor colorWithSRGBRed:1
                         green:0xee / 255.0
                          blue:0xd3 / 255.0
                         alpha:1] setFill];
    [tile_path fill];
  }
  {
    gfx::ScopedNSGraphicsContextSaveGState scoped_layers;
    [tile_path addClip];
    const CGFloat stops[] = {0, 0.25, 0.5, 0.75, 1};
    NSGradient* gradient = [[NSGradient alloc]
        initWithColors:@[
          [NSColor colorWithSRGBRed:1 green:0xfb / 255.0 blue:0xf6 / 255.0 alpha:1],
          [NSColor colorWithSRGBRed:1 green:0xf8 / 255.0 blue:0xed / 255.0 alpha:1],
          [NSColor colorWithSRGBRed:1 green:0xf4 / 255.0 blue:0xe5 / 255.0 alpha:1],
          [NSColor colorWithSRGBRed:1 green:0xf1 / 255.0 blue:0xdc / 255.0 alpha:1],
          [NSColor colorWithSRGBRed:1 green:0xee / 255.0 blue:0xd3 / 255.0 alpha:1],
        ]
              atLocations:stops
               colorSpace:NSColorSpace.sRGBColorSpace];
    [gradient drawFromPoint:NSMakePoint(NSMidX(tile), NSMaxY(tile))
                    toPoint:NSMakePoint(NSMidX(tile), NSMinY(tile))
                    options:NSGradientDrawsBeforeStartingLocation |
                            NSGradientDrawsAfterEndingLocation];
    NSGraphicsContext.currentContext.imageInterpolation =
        NSImageInterpolationHigh;

    const NSTimeInterval elapsed =
        reduce_motion || _bounceStart.is_null()
            ? 0
            : (base::TimeTicks::Now() - _bounceStart).InSecondsF();
    auto place = [&](NSImage* image, CGFloat x, CGFloat y, CGFloat w, CGFloat h,
                     CGFloat scale, CGFloat tx, CGFloat ty, CGFloat opacity) {
      const CGFloat base_w = w * kGroupScale;
      const CGFloat base_h = h * kGroupScale;
      const CGFloat cx = kGroupOrigin + (x + tx) * kGroupScale + base_w / 2;
      const CGFloat cy = kGroupOrigin + (y + ty) * kGroupScale + base_h / 2;
      const CGFloat dw = base_w * scale;
      const CGFloat dh = base_h * scale;
      const NSRect dest = box(cx - dw / 2, cy - dh / 2, dw, dh);
      [image drawInRect:dest
               fromRect:NSZeroRect
              operation:NSCompositingOperationSourceOver
               fraction:opacity];
    };
    place(star, 147, 275, 581, 626, 1, 0, 0, 1);
    place(orb, 629, 219, 135, 136, OrbScale(CyclePhase(elapsed, 0)), 0, 0, 1);
    auto line = [&](NSImage* image, CGFloat x, CGFloat y, CGFloat w, CGFloat h,
                    CGFloat dx, CGFloat dy, NSTimeInterval delay) {
      const LinePose pose = PoseForLine(CyclePhase(elapsed, delay));
      place(image, x, y, w, h, 1, pose.travel * 16 * dx, pose.travel * 16 * dy,
            pose.opacity);
    };
    line(line1, 756, 122, 50, 74, 0.543, -0.84, 0);
    line(line2, 788, 179, 74, 53, 0.846, -0.534, 0.06);
    line(line3, 802, 261, 75, 36, 0.999, -0.053, 0.12);
  }
  return YES;
}


@end

@implementation DockIcon {
  // The time that the icon was last updated.
  base::TimeTicks _lastUpdate;

  // If true, the state has changed in a significant way since the last icon
  // update and throttling should not prevent icon redraw.
  BOOL _forceUpdate;

  NSTimer* _bounceTimer;

  // If true, the activation and reduced-motion attention-bounce observers
  // are registered.
  BOOL _bounceWatching;
  BOOL _launchBounceStarted;
}

+ (DockIcon*)sharedDockIcon {
  static DockIcon* icon = [] {
    NSApp.dockTile.contentView = [[DockTileView alloc] init];
    return [[DockIcon alloc] init];
  }();

  return icon;
}

- (instancetype)init {
  if (self = [super init]) {
    // Register for the icon appearance configuration change. This is an
    // unexported constant, unfortunately, but a string usage works just fine.
    // See -[NSWorkspace _postIconAppearanceDidChangeNotification].
    [NSWorkspace.sharedWorkspace.notificationCenter
        addObserver:self
           selector:@selector(iconAppearanceConfigurationDidChange:)
               name:kIconAppearanceConfigurationDidChangeNotification
             object:nil];
  }
  return self;
}

- (void)dealloc {
  [_bounceTimer invalidate];
  if (_bounceWatching) {
    [NSNotificationCenter.defaultCenter
        removeObserver:self
                  name:NSApplicationDidBecomeActiveNotification
                object:nil];
    [NSWorkspace.sharedWorkspace.notificationCenter
        removeObserver:self
                  name:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
                object:nil];
  }
  [NSWorkspace.sharedWorkspace.notificationCenter
      removeObserver:self
                name:kIconAppearanceConfigurationDidChangeNotification
              object:nil];
}

- (void)iconAppearanceConfigurationDidChange:(NSNotification*)note {
  _forceUpdate = YES;
  [self updateIcon];
}

- (void)updateIcon {
  CHECK_CURRENTLY_ON(BrowserThread::UI, base::NotFatalUntil::M162);

  constexpr base::TimeDelta kUpdateFrequencyCap = base::Hertz(5);

  base::TimeTicks now = base::TimeTicks::Now();
  base::TimeDelta timeSinceLastUpdate = now - _lastUpdate;
  if (!_forceUpdate && timeSinceLastUpdate < kUpdateFrequencyCap) {
    return;
  }

  _lastUpdate = now;
  _forceUpdate = NO;

  [NSApp.dockTile display];
}

- (void)setDownloads:(int)downloads {
  CHECK_CURRENTLY_ON(BrowserThread::UI, base::NotFatalUntil::M162);
  DockTileView* dockTileView =
      base::apple::ObjCCast<DockTileView>(NSApp.dockTile.contentView);

  if (downloads != dockTileView.downloads) {
    dockTileView.downloads = downloads;
    _forceUpdate = YES;
  }
}

- (void)setIndeterminate:(BOOL)indeterminate {
  CHECK_CURRENTLY_ON(BrowserThread::UI, base::NotFatalUntil::M162);
  DockTileView* dockTileView =
      base::apple::ObjCCast<DockTileView>(NSApp.dockTile.contentView);

  if (indeterminate != dockTileView.indeterminate) {
    dockTileView.indeterminate = indeterminate;
    _forceUpdate = YES;
  }
}

- (void)setProgress:(float)progress {
  CHECK_CURRENTLY_ON(BrowserThread::UI, base::NotFatalUntil::M162);
  DockTileView* dockTileView =
      base::apple::ObjCCast<DockTileView>(NSApp.dockTile.contentView);

  dockTileView.progress = progress;
}


- (void)startWatchingBounce {
  if (_bounceWatching) {
    return;
  }
  _bounceWatching = YES;
  [NSNotificationCenter.defaultCenter
      addObserver:self
         selector:@selector(bounceShouldStop:)
             name:NSApplicationDidBecomeActiveNotification
           object:nil];
  [NSWorkspace.sharedWorkspace.notificationCenter
      addObserver:self
         selector:@selector(bounceMotionChanged:)
             name:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
           object:nil];
}

- (void)startBounceForView:(DockTileView*)view {
  view.bounceStart = base::TimeTicks::Now();
  if (!_bounceTimer) {
    _bounceTimer = [NSTimer timerWithTimeInterval:1.0 / 15.0
                                           target:self
                                         selector:@selector(bounceTick)
                                         userInfo:nil
                                          repeats:YES];
    [NSRunLoop.mainRunLoop addTimer:_bounceTimer forMode:NSRunLoopCommonModes];
  }
  [NSApp.dockTile display];
}

- (void)stopBounce {
  [_bounceTimer invalidate];
  _bounceTimer = nil;
  DockTileView* view =
      base::apple::ObjCCast<DockTileView>(NSApp.dockTile.contentView);
  if (view && !view.bounceStart.is_null()) {
    view.bounceStart = base::TimeTicks();
    [NSApp.dockTile display];
  }
}

- (void)bounceTick {
  DockTileView* view =
      base::apple::ObjCCast<DockTileView>(NSApp.dockTile.contentView);
  if (!view || view.bounceStart.is_null()) {
    [self stopBounce];
    return;
  }
  const NSTimeInterval elapsed =
      (base::TimeTicks::Now() - view.bounceStart).InSecondsF();
  if ((!view.launchBounceActive && NSApp.active) || NSApp.hidden ||
      elapsed >= kDockCycleSeconds || elapsed > kDockBounceCapSeconds) {
    view.attentionStillPose = NO;
    view.launchBounceActive = NO;
    [self stopBounce];
    return;
  }
  if (NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion) {
    view.attentionStillPose = view.attentionRequestActive;
    view.launchBounceActive = NO;
    [self stopBounce];
    return;
  }
  [NSApp.dockTile display];
}

- (void)bounceShouldStop:(NSNotification*)note {
  DockTileView* view =
      base::apple::ObjCCast<DockTileView>(NSApp.dockTile.contentView);
  if (!view) {
    return;
  }
  const BOOL redraw = view.attentionStillPose;
  view.attentionRequestActive = NO;
  view.attentionStillPose = NO;
  // App activation ends attention bounces, but the explicit launch cycle is
  // timed independently and must finish its one 1.2 s pass.
  if (!view.launchBounceActive) {
    [self stopBounce];
  }
  if (redraw) {
    [NSApp.dockTile display];
  }
}

- (void)bounceMotionChanged:(NSNotification*)note {
  DockTileView* view =
      base::apple::ObjCCast<DockTileView>(NSApp.dockTile.contentView);
  if (!view) {
    return;
  }
  const BOOL reduce_motion =
      NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
  view.attentionStillPose = view.attentionRequestActive && reduce_motion;
  if (view.launchBounceActive && reduce_motion) {
    view.launchBounceActive = NO;
    [self stopBounce];
    [NSApp.dockTile display];
    return;
  }
  if (!view.bounceStart.is_null()) {
    view.launchBounceActive = NO;
    [self stopBounce];
  } else {
    [NSApp.dockTile display];
  }
}

- (void)noteAttentionBounce {
  // The caller requested the system bounce one moment ago; the app may
  // have activated since. Reduced motion keeps the resting icon: the
  // system bounce is outside the app's control, only the inner motion
  // stops.
  if (!NSThread.isMainThread || NSApp.active || NSApp.hidden) {
    return;
  }
  DockTileView* view =
      base::apple::ObjCCast<DockTileView>(NSApp.dockTile.contentView);
  if (!view) {
    return;
  }
  view.launchBounceActive = NO;
  view.attentionRequestActive = YES;
  [self startWatchingBounce];
  if (NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion) {
    view.attentionStillPose = YES;
    [NSApp.dockTile display];
    return;
  }
  view.attentionStillPose = NO;
  // A retrigger while the cycle runs restarts its window.
  [self startBounceForView:view];
}

- (void)noteLaunchBounce {
  if (!NSThread.isMainThread || _launchBounceStarted) {
    return;
  }
  _launchBounceStarted = YES;
  DockTileView* view =
      base::apple::ObjCCast<DockTileView>(NSApp.dockTile.contentView);
  if (!view ||
      NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion) {
    return;
  }
  view.attentionRequestActive = NO;
  view.attentionStillPose = NO;
  view.launchBounceActive = YES;
  [self startWatchingBounce];
  [self startBounceForView:view];
}

- (void)cancelAttentionBounce {
  DockTileView* view =
      base::apple::ObjCCast<DockTileView>(NSApp.dockTile.contentView);
  view.attentionRequestActive = NO;
  view.attentionStillPose = NO;
  if (!view.launchBounceActive) {
    [self stopBounce];
  }
  [NSApp.dockTile display];
}

@end

namespace chrome {

namespace {

// The outstanding NSInformationalRequest id, 0 when none. An informational
// request bounces once and stays cancellable until activation, so an id
// left here only means the waiting state has not cleared yet.
NSInteger g_dock_attention_request = 0;

}  // namespace

void MagicanRequestDockAttention() {
  if (!NSThread.isMainThread || NSApp.active || NSApp.hidden ||
      g_dock_attention_request != 0) {
    return;
  }
  g_dock_attention_request =
      [NSApp requestUserAttention:NSInformationalRequest];
  [[DockIcon sharedDockIcon] noteAttentionBounce];
}

void MagicanCancelDockAttention() {
  if (!NSThread.isMainThread || g_dock_attention_request == 0) {
    return;
  }
  [NSApp cancelUserAttentionRequest:g_dock_attention_request];
  g_dock_attention_request = 0;
  [[DockIcon sharedDockIcon] cancelAttentionBounce];
}

}  // namespace chrome
