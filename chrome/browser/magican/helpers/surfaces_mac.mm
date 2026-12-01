// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/surfaces_mac.h"

#import <AppKit/AppKit.h>
#import <CoreFoundation/CoreFoundation.h>
#import <WebKit/WebKit.h>
#include <dispatch/dispatch.h>
#include <stdint.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "base/apple/foundation_util.h"
#include "base/check.h"
#include "base/json/json_writer.h"
#include "base/strings/string_util.h"
#include "base/strings/sys_string_conversions.h"
#include "chrome/browser/magican/helpers/surface_assets_mac.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace {

enum class Kind { kHud, kDraw, kAssist, kNotify, kPicker, kOrb, kAttention };

struct SurfaceSpec {
  Kind kind;
  NSString* __unsafe_unretained label;
  NSString* __unsafe_unretained route;
  NSInteger level;
  bool key;
};

const SurfaceSpec kSurfaces[] = {
    {Kind::kHud, @"overlay", @"/hud", NSFloatingWindowLevel, true},
    {Kind::kDraw, @"draw-overlay", @"/draw-overlay", 102, false},
    {Kind::kAssist, @"contextual-assist", @"/contextual-assist",
     NSFloatingWindowLevel, false},
    {Kind::kNotify, @"notify-overlay", @"/notify-overlay", 103, false},
    {Kind::kPicker, @"screen-region-picker", @"/screen-region-picker",
     NSFloatingWindowLevel, true},
    {Kind::kOrb, @"magician-notch-orb", @"/orb", NSStatusWindowLevel, true},
    {Kind::kAttention, @"notch-attention",
     @"/attention?native_attention=1&notch_attention=1", NSStatusWindowLevel,
     true},
};

constexpr NSInteger kDrawBlackboardSeconds = 15;
NSString* const kInvokeHandler = @"desktopSurface";

NSNumber* FiniteNumber(id value) {
  NSNumber* number = base::apple::ObjCCast<NSNumber>(value);
  return number &&
                 CFGetTypeID((__bridge CFTypeRef)number) !=
                     CFBooleanGetTypeID() &&
                 std::isfinite(number.doubleValue)
             ? number
             : nil;
}

NSNumber* Boolean(id value) {
  NSNumber* number = base::apple::ObjCCast<NSNumber>(value);
  return number &&
                 CFGetTypeID((__bridge CFTypeRef)number) == CFBooleanGetTypeID()
             ? number
             : nil;
}

CGDirectDisplayID DisplayId(NSScreen* screen) {
  return [screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
}

NSScreen* FindScreen(CGDirectDisplayID requested, bool primary) {
  NSArray<NSScreen*>* screens = NSScreen.screens;
  NSPoint mouse = NSEvent.mouseLocation;
  for (NSScreen* screen in screens) {
    if (requested ? DisplayId(screen) == requested
                  : !primary && NSMouseInRect(mouse, screen.frame, NO)) {
      return screen;
    }
  }
  return requested ? nil : screens.firstObject;
}

NSRect Centered(NSRect bounds, CGFloat width, CGFloat height) {
  return NSMakeRect(NSMidX(bounds) - width / 2, NSMidY(bounds) - height / 2,
                    width, height);
}

NSRect FitAt(NSRect bounds, NSPoint point, NSSize size) {
  size.width = std::min(size.width, NSWidth(bounds));
  size.height = std::min(size.height, NSHeight(bounds));
  return NSMakeRect(
      std::clamp(point.x, NSMinX(bounds), NSMaxX(bounds) - size.width),
      std::clamp(point.y, NSMinY(bounds), NSMaxY(bounds) - size.height),
      size.width, size.height);
}

NSRect FrameFor(const SurfaceSpec& surface,
                NSScreen* screen,
                bool expanded,
                CGFloat notify_height,
                NSPoint cursor) {
  const NSRect frame = screen.frame;
  const NSRect work = screen.visibleFrame;
  const CGFloat station_top =
      NSMaxY(frame) - std::max<CGFloat>(25, screen.safeAreaInsets.top) - 18;
  switch (surface.kind) {
    case Kind::kHud:
      return expanded
                 ? Centered(work, NSWidth(work) * 0.92, NSHeight(work) * 0.9)
                 : Centered(frame,
                            std::min<CGFloat>(1000, NSWidth(frame) * 0.9),
                            std::min<CGFloat>(760, NSHeight(frame) * 0.9));
    case Kind::kDraw:
    case Kind::kPicker:
      return frame;
    case Kind::kAssist: {
      const NSSize size = expanded ? NSMakeSize(456, 520) : NSMakeSize(38, 38);
      const CGFloat offset = (expanded ? 18 : 8) / screen.backingScaleFactor;
      return FitAt(
          work, NSMakePoint(cursor.x + offset, cursor.y - size.height - offset),
          size);
    }
    case Kind::kNotify:
      return FitAt(NSInsetRect(frame, 12, 12),
                   NSMakePoint(NSMaxX(frame) - 312, NSMinY(frame) + 24),
                   NSMakeSize(300, notify_height));
    case Kind::kOrb:
      return FitAt(frame, NSMakePoint(NSMaxX(frame) - 40, station_top - 106),
                   NSMakeSize(40, 106));
    case Kind::kAttention:
      return FitAt(frame, NSMakePoint(NSMaxX(frame) - 440, station_top - 546),
                   NSMakeSize(400, 532));
  }
}

NSArray<NSString*>* EventNames(Kind kind) {
  switch (kind) {
    case Kind::kHud:
      return @[ @"overlay-focus-input", @"overlay-state", @"hud-window-mode" ];
    case Kind::kDraw:
      return @[
        @"overlay-draw-shape", @"tutor-overlay-status",
        @"overlay-explain-deeper-request", @"overlay-replay-request",
        @"overlay-keep-showing-request"
      ];
    case Kind::kAssist:
      return @[
        @"contextual-assist-target", @"contextual-assist-display",
        @"contextual-assist-dismiss-request"
      ];
    case Kind::kNotify:
      return @[ @"notifications-enabled-changed", @"app-theme-changed" ];
    case Kind::kPicker:
      return @[ @"screen-region-picker-reset" ];
    case Kind::kOrb:
      return @[
        @"orb://phase", @"orb://presentation", @"orb://caption",
        @"orb://caption-clear", @"orb://audio-level", @"orb://ended",
        @"orb://intro", @"notch://inbox", @"notch://pointer", @"notch://report",
        @"notch://runs-select"
      ];
    case Kind::kAttention:
      return @[];
  }
}

bool AdmitAttention(const base::DictValue& params) {
  const std::string* selected = params.FindString("server_origin");
  const std::string* target = params.FindString("attention_url");
  if (!selected || !target) {
    return false;
  }

  // The selected origin is supplied separately by the authenticated browser.
  // At the checkpoint it comes from trusted launch configuration.
  const GURL server(*selected);
  const GURL page(*target);
  const auto origin = url::Origin::Create(server);
  const bool safe_scheme =
      server.SchemeIs("https") ||
      (server.SchemeIs("http") &&
       (server.host() == "localhost" || server.host() == "127.0.0.1" ||
        server.host() == "[::1]"));
  return safe_scheme && !origin.opaque() && !server.has_username() &&
         !server.has_password() && server.path() == "/" &&
         !server.has_query() && !server.has_ref() && page.is_valid() &&
         !page.has_username() && !page.has_password() && !page.has_ref() &&
         url::Origin::Create(page) == origin && page.path() == "/attention" &&
         page.query() == "native_attention=1&notch_attention=1";
}

id JSONValue(const base::Value& value) {
  auto json = base::WriteJson(value);
  if (!json) {
    return nil;
  }
  return [NSJSONSerialization
      JSONObjectWithData:[NSData dataWithBytes:json->data() length:json->size()]
                 options:NSJSONReadingFragmentsAllowed
                   error:nil];
}

}  // namespace

// WebKit does not expose these macOS window-host settings in its public
// headers. Use the same selectors as the Tauri host and guard each call.
@interface WKWebView (MagicanDesktopBacking)
- (void)_setDrawsBackground:(BOOL)drawsBackground;
@end

@interface WKPreferences (MagicanDesktopScheduling)
- (void)_setHiddenPageDOMTimerThrottlingEnabled:(BOOL)enabled;
- (void)_setHiddenPageDOMTimerThrottlingAutoIncreases:(BOOL)enabled;
@end

@interface MagicanSurfacePanel : NSPanel
@property(nonatomic) BOOL admitsKey;
@end

@implementation MagicanSurfacePanel
@synthesize admitsKey = _admitsKey;

- (BOOL)canBecomeKeyWindow {
  return self.admitsKey;
}

- (BOOL)canBecomeMainWindow {
  return NO;
}
@end

@interface MagicanDesktopSurface : NSObject <NSWindowDelegate,
                                             WKNavigationDelegate,
                                             WKScriptMessageHandlerWithReply,
                                             WKUIDelegate>
@property(nonatomic, copy, readonly) NSString* lease;
@property(nonatomic, strong, readonly) MagicanSurfacePanel* panel;
@property(nonatomic, copy, readonly) NSString* state;
@property(nonatomic, readonly) BOOL blackboard;
@property(nonatomic, copy) NSString* drawOwner;
@property(nonatomic) BOOL browserPresented;
- (instancetype)initWithSpec:(const SurfaceSpec&)spec
                      screen:(NSScreen*)screen
                       lease:(NSString*)lease
                   emitState:
                       (const magican::helpers::SurfaceStateCallback&)emitState;
- (void)show;
- (void)hide;
- (void)hideWithState:(NSString*)state;
- (void)setSurfaceState:(NSString*)state;
- (void)restartPicker;
- (void)stopTakingKeys;
- (void)failNavigation;
- (void)dispose;
- (void)setBlackboard:(BOOL)blackboard;
- (void)sendEvent:(NSString*)event payload:(id)payload;
- (BOOL)acceptBrowserEvent:(NSString*)event payload:(id)payload;
- (base::DictValue)status;
@end

@implementation MagicanDesktopSurface {
  const SurfaceSpec* _spec;
  NSURL* _document;
  WKWebView* _view;
  NSScreen* _screen;
  NSPoint _anchor;
  NSRect _initialScreenFrame;
  CGFloat _initialScreenScale;
  CGFloat _notifyHeight;
  BOOL _expanded;
  BOOL _committed;
  BOOL _wantsVisible;
  BOOL _disposed;
  NSMutableDictionary<NSNumber*, NSString*>* _subscriptions;
  NSMutableDictionary<NSString*, id>* _latest;
  base::DictValue _selection;
  magican::helpers::SurfaceStateCallback _emitState;
  NSUInteger _blackboardGeneration;
}

@synthesize lease = _lease;
@synthesize panel = _panel;
@synthesize state = _state;
@synthesize blackboard = _blackboard;
@synthesize drawOwner = _drawOwner;
@synthesize browserPresented = _browserPresented;

- (instancetype)initWithSpec:(const SurfaceSpec&)spec
                      screen:(NSScreen*)screen
                       lease:(NSString*)lease
                   emitState:(const magican::helpers::SurfaceStateCallback&)
                                 emitState {
  if (!(self = [super init])) {
    return nil;
  }
  _spec = &spec;
  _screen = screen;
  _lease = [lease copy];
  _emitState = emitState;
  _state = @"pending";
  _anchor = NSEvent.mouseLocation;
  _initialScreenFrame = screen.frame;
  _initialScreenScale = screen.backingScaleFactor;
  _notifyHeight = 1;
  _subscriptions = [[NSMutableDictionary alloc] init];
  _latest = [[NSMutableDictionary alloc] init];
  _document = [NSURL URLWithString:[@"magican://desktop-helpers"
                                       stringByAppendingString:spec.route]];
  NSURL* script_url = [NSBundle.mainBundle URLForResource:@"desktop_bridge"
                                            withExtension:@"js"];
  NSString* script =
      script_url ? [NSString stringWithContentsOfURL:script_url
                                            encoding:NSUTF8StringEncoding
                                               error:nil]
                 : nil;
  if (!script) {
    return nil;
  }
  NSString* label = [NSString stringWithFormat:@"\"%@\"", spec.label];
  script = [script stringByReplacingOccurrencesOfString:@"__WINDOW_LABEL__"
                                             withString:label];

  WKWebViewConfiguration* config = [[WKWebViewConfiguration alloc] init];
  config.websiteDataStore = WKWebsiteDataStore.nonPersistentDataStore;
  config.preferences.javaScriptCanOpenWindowsAutomatically = NO;
  [config setURLSchemeHandler:[[MagicanSurfaceAssets alloc]
                                  initWithDocument:_document
                                               orb:spec.kind == Kind::kOrb]
                 forURLScheme:magican::helpers::kSurfaceScheme];
  [config.userContentController
      addUserScript:
          [[WKUserScript alloc]
                initWithSource:script
                 injectionTime:WKUserScriptInjectionTimeAtDocumentStart
              forMainFrameOnly:YES]];
  [config.userContentController
      addScriptMessageHandlerWithReply:self
                          contentWorld:WKContentWorld.pageWorld
                                  name:kInvokeHandler];
  _view = [[WKWebView alloc] initWithFrame:NSZeroRect configuration:config];
  _view.navigationDelegate = self;
  _view.UIDelegate = self;
  // WebKit fills its page backing independently of the AppKit panel.
  // Match the transparent WKWebView backing used by the Tauri surfaces.
  if ([_view respondsToSelector:@selector(_setDrawsBackground:)]) {
    [_view _setDrawsBackground:NO];
  }
  if (spec.kind == Kind::kNotify) {
    WKPreferences* prefs = _view.configuration.preferences;
    if ([prefs respondsToSelector:@selector
               (_setHiddenPageDOMTimerThrottlingEnabled:)]) {
      [prefs _setHiddenPageDOMTimerThrottlingEnabled:NO];
    }
    if ([prefs respondsToSelector:@selector
               (_setHiddenPageDOMTimerThrottlingAutoIncreases:)]) {
      [prefs _setHiddenPageDOMTimerThrottlingAutoIncreases:NO];
    }
  }

  _panel = [[MagicanSurfacePanel alloc]
      initWithContentRect:FrameFor(spec, screen, false, 1, _anchor)
                styleMask:NSWindowStyleMaskBorderless |
                          NSWindowStyleMaskNonactivatingPanel
                  backing:NSBackingStoreBuffered
                    defer:NO];
  _panel.releasedWhenClosed = NO;
  _panel.admitsKey = spec.key;
  _panel.delegate = self;
  _panel.contentView = _view;
  _panel.opaque = NO;
  _panel.backgroundColor = NSColor.clearColor;
  _panel.hasShadow = NO;
  _panel.level = spec.level;
  _panel.floatingPanel = YES;
  _panel.hidesOnDeactivate = NO;
  _panel.becomesKeyOnlyIfNeeded = YES;
  _panel.ignoresMouseEvents =
      spec.kind == Kind::kDraw || spec.kind == Kind::kNotify;
  if (spec.kind == Kind::kOrb || spec.kind == Kind::kAttention) {
    _panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                NSWindowCollectionBehaviorFullScreenAuxiliary |
                                NSWindowCollectionBehaviorStationary |
                                NSWindowCollectionBehaviorIgnoresCycle;
  }
  [NSNotificationCenter.defaultCenter
      addObserver:self
         selector:@selector(screenParametersChanged:)
             name:NSApplicationDidChangeScreenParametersNotification
           object:nil];
  [_view loadRequest:[NSURLRequest requestWithURL:_document]];
  return self;
}

- (void)show {
  if (!_browserPresented) {
    return;
  }
  _wantsVisible = YES;
  if (!_committed || _disposed) {
    return;
  }
  _panel.level = _spec->kind == Kind::kHud && _expanded ? NSNormalWindowLevel
                                                        : _spec->level;
  if (_spec->kind == Kind::kNotify) {
    _panel.alphaValue = 1;
    _panel.ignoresMouseEvents = NO;
  }
  if (_spec->kind == Kind::kHud || _spec->kind == Kind::kPicker) {
    [_panel makeKeyAndOrderFront:nil];
  } else {
    [_panel orderFrontRegardless];
  }
  [self setSurfaceState:@"visible"];
}

- (void)hide {
  [self hideWithState:@"hidden"];
}

- (void)hideWithState:(NSString*)state {
  _wantsVisible = NO;
  [self setBlackboard:NO];
  if (_spec->kind == Kind::kNotify && _committed && !_disposed) {
    [self stopTakingKeys];
    _panel.ignoresMouseEvents = YES;
    _panel.alphaValue = 0;
    [_panel orderFrontRegardless];
  } else {
    [_panel orderOut:nil];
  }
  [self setSurfaceState:state];
}

- (void)setSurfaceState:(NSString*)state {
  if ([_state isEqualToString:state]) {
    return;
  }
  _state = [state copy];
  if (!_disposed) {
    _emitState.Run(base::SysNSStringToUTF8(_spec->label),
                   base::SysNSStringToUTF8(_lease),
                   base::SysNSStringToUTF8(_state));
  }
}

- (void)stopTakingKeys {
  _panel.admitsKey = NO;
  if (_panel.isKeyWindow) {
    // Let AppKit release the nonactivating panel's keyboard focus.
    [_panel orderOut:nil];
    if (_wantsVisible) {
      [_panel orderFrontRegardless];
    }
  }
}

- (void)restartPicker {
  _selection.clear();
  [self sendEvent:@"screen-region-picker-reset" payload:NSNull.null];
}

- (void)dispose {
  _disposed = YES;
  _browserPresented = NO;
  [NSNotificationCenter.defaultCenter removeObserver:self];
  [self hide];
  _view.navigationDelegate = nil;
  _view.UIDelegate = nil;
  [_view.configuration.userContentController
      removeScriptMessageHandlerForName:kInvokeHandler
                           contentWorld:WKContentWorld.pageWorld];
  [_view stopLoading];
  _panel.delegate = nil;
  [_panel close];
}

- (void)setBlackboard:(BOOL)blackboard {
  if (_spec->kind != Kind::kDraw) {
    return;
  }
  if (_blackboard == blackboard && !blackboard) {
    return;
  }
  _blackboard = blackboard;
  const NSUInteger generation = ++_blackboardGeneration;
  _panel.ignoresMouseEvents = !blackboard;
  if (blackboard) {
    _panel.admitsKey = YES;
    [_panel makeKeyWindow];
    __weak MagicanDesktopSurface* weak_self = self;
    dispatch_after(
        dispatch_time(DISPATCH_TIME_NOW, kDrawBlackboardSeconds * NSEC_PER_SEC),
        dispatch_get_main_queue(), ^{
          MagicanDesktopSurface* surface = weak_self;
          if (surface && surface->_blackboardGeneration == generation) {
            [surface hide];
          }
        });
  } else {
    [self stopTakingKeys];
  }
}

- (void)screenParametersChanged:(NSNotification*)notification {
  NSScreen* screen = FindScreen(DisplayId(_screen), false);
  if (!screen || !NSEqualRects(screen.frame, _initialScreenFrame) ||
      screen.backingScaleFactor != _initialScreenScale) {
    _browserPresented = NO;
    [self failNavigation];
  }
}

- (BOOL)windowShouldClose:(NSWindow*)sender {
  [self hide];
  return NO;
}

- (void)windowDidResignKey:(NSNotification*)notification {
  if (_blackboard) {
    [self hide];
  }
  if (_spec->kind == Kind::kHud) {
    __weak MagicanDesktopSurface* weak_self = self;
    dispatch_async(dispatch_get_main_queue(), ^{
      MagicanDesktopSurface* surface = weak_self;
      if (surface && !surface->_expanded && !surface->_panel.isKeyWindow &&
          surface->_wantsVisible && !surface->_disposed) {
        [surface hide];
      }
    });
  }
}

- (void)webView:(WKWebView*)view
    decidePolicyForNavigationAction:(WKNavigationAction*)action
                    decisionHandler:
                        (void (^)(WKNavigationActionPolicy))decision {
  BOOL admitted =
      !_disposed && action.targetFrame.isMainFrame &&
      [action.request.HTTPMethod isEqualToString:@"GET"] &&
      magican::helpers::IsSurfaceDocument(action.request.URL, _document);
  decision(admitted ? WKNavigationActionPolicyAllow
                    : WKNavigationActionPolicyCancel);
}

- (void)webView:(WKWebView*)view
    didStartProvisionalNavigation:(WKNavigation*)navigation {
  _committed = NO;
  [_subscriptions removeAllObjects];
}

- (void)webView:(WKWebView*)view didCommitNavigation:(WKNavigation*)navigation {
  _committed = magican::helpers::IsSurfaceDocument(view.URL, _document);
  if (!_committed) {
    return;
  }
  if (_wantsVisible) {
    [self show];
  } else {
    [self hide];
  }
}

- (void)failNavigation {
  _committed = NO;
  _browserPresented = NO;
  [self hideWithState:@"failed"];
}

- (void)webView:(WKWebView*)view
    didFailProvisionalNavigation:(WKNavigation*)navigation
                       withError:(NSError*)error {
  [self failNavigation];
}

- (void)webView:(WKWebView*)view
    didFailNavigation:(WKNavigation*)navigation
            withError:(NSError*)error {
  [self failNavigation];
}

- (void)webViewWebContentProcessDidTerminate:(WKWebView*)view {
  [self failNavigation];
}

- (void)webView:(WKWebView*)view
    requestMediaCapturePermissionForOrigin:(WKSecurityOrigin*)origin
                          initiatedByFrame:(WKFrameInfo*)frame
                                      type:(WKMediaCaptureType)type
                           decisionHandler:
                               (void (^)(WKPermissionDecision))decision {
  decision(WKPermissionDecisionDeny);
}

- (void)webView:(WKWebView*)view
    runOpenPanelWithParameters:(WKOpenPanelParameters*)parameters
              initiatedByFrame:(WKFrameInfo*)frame
             completionHandler:(void (^)(NSArray<NSURL*>*))completion {
  completion(nil);
}

- (void)sendEvent:(NSString*)event payload:(id)payload {
  if (!_committed || !_browserPresented || _disposed ||
      !magican::helpers::IsSurfaceDocument(_view.URL, _document)) {
    return;
  }
  [_view
      callAsyncJavaScript:@"window.__magicanDesktopSurfaceEvent(event, payload)"
                arguments:@{@"event" : event, @"payload" : payload}
                  inFrame:nil
           inContentWorld:WKContentWorld.pageWorld
        completionHandler:nil];
}

- (BOOL)acceptBrowserEvent:(NSString*)event payload:(id)payload {
  if (!event || !payload || ![EventNames(_spec->kind) containsObject:event]) {
    return NO;
  }
  // These stores have an initial getter. Retain the newest value across the
  // document's mount so events sent immediately after acquire are still seen.
  if ([event isEqualToString:@"contextual-assist-display"] ||
      [event isEqualToString:@"contextual-assist-target"] ||
      [event isEqualToString:@"orb://presentation"] ||
      [event isEqualToString:@"orb://phase"] ||
      [event isEqualToString:@"app-theme-changed"] ||
      [event isEqualToString:@"notifications-enabled-changed"] ||
      [event isEqualToString:@"tutor-overlay-status"]) {
    _latest[event] = payload;
  }
  if ([event isEqualToString:@"overlay-draw-shape"]) {
    NSDictionary* shape = base::apple::ObjCCast<NSDictionary>(payload);
    id space = shape[@"coordinate_space"];
    if (!shape ||
        (space && ![space isEqual:@"model"] && ![space isEqual:@"overlay"])) {
      return NO;
    }
  }
  if ([event isEqualToString:@"overlay-draw-shape"] &&
      ![_subscriptions.allValues containsObject:event]) {
    NSMutableArray* pending = _latest[@"draw-shapes"];
    if (!pending) {
      pending = [[NSMutableArray alloc] init];
      _latest[@"draw-shapes"] = pending;
    }
    if (pending.count < 64) {
      [pending addObject:payload];
    }
    return YES;
  }
  [self sendEvent:event payload:payload];
  return YES;
}

- (base::DictValue)status {
  NSRect frame = _panel.frame;
  return base::DictValue()
      .Set("frame_points", base::DictValue()
                               .Set("x", NSMinX(frame))
                               .Set("y", NSMinY(frame))
                               .Set("width", NSWidth(frame))
                               .Set("height", NSHeight(frame)))
      .Set("backing_scale", _panel.backingScaleFactor)
      .Set("state", base::SysNSStringToUTF8(_state))
      .Set("display", static_cast<double>(DisplayId(_panel.screen ?: _screen)))
      .Set("blackboard", _blackboard)
      .Set("selection", _selection.Clone());
}

- (id)takePickerSelection:(NSDictionary*)args {
  NSDictionary* box = base::apple::ObjCCast<NSDictionary>(args[@"selection"]);
  NSNumber* x = FiniteNumber(box[@"x"]);
  NSNumber* y = FiniteNumber(box[@"y"]);
  NSNumber* w = FiniteNumber(box[@"width"]);
  NSNumber* h = FiniteNumber(box[@"height"]);
  NSNumber* vw = FiniteNumber(box[@"viewportWidth"]);
  NSNumber* vh = FiniteNumber(box[@"viewportHeight"]);
  if (!_panel.visible || !x || !y || !w || !h || !vw || !vh ||
      vw.doubleValue <= 0 || vh.doubleValue <= 0 ||
      !std::isfinite(x.doubleValue + w.doubleValue) ||
      !std::isfinite(y.doubleValue + h.doubleValue)) {
    return nil;
  }
  NSScreen* screen = FindScreen(DisplayId(_screen), false);
  if (!screen || !NSEqualRects(screen.frame, _initialScreenFrame) ||
      screen.backingScaleFactor != _initialScreenScale) {
    [self hide];
    return nil;
  }

  const double x1 =
      std::clamp(std::min(x.doubleValue, x.doubleValue + w.doubleValue), 0.0,
                 vw.doubleValue);
  const double x2 =
      std::clamp(std::max(x.doubleValue, x.doubleValue + w.doubleValue), 0.0,
                 vw.doubleValue);
  const double y1 =
      std::clamp(std::min(y.doubleValue, y.doubleValue + h.doubleValue), 0.0,
                 vh.doubleValue);
  const double y2 =
      std::clamp(std::max(y.doubleValue, y.doubleValue + h.doubleValue), 0.0,
                 vh.doubleValue);
  if (x2 - x1 < 4 || y2 - y1 < 4) {
    return nil;
  }
  // Convert viewport coordinates to display-local, top-left backing pixels.
  // The display ID disambiguates origins on mixed-scale monitors.
  const NSRect pixels = [_panel convertRectToBacking:_panel.contentView.bounds];
  const double left = std::floor((x1 / vw.doubleValue) * NSWidth(pixels));
  const double top = std::floor((y1 / vh.doubleValue) * NSHeight(pixels));
  const double right = std::ceil((x2 / vw.doubleValue) * NSWidth(pixels));
  const double bottom = std::ceil((y2 / vh.doubleValue) * NSHeight(pixels));
  _selection.Set("x", left);
  _selection.Set("y", top);
  _selection.Set("width", right - left);
  _selection.Set("height", bottom - top);
  [self hide];
  return NSNull.null;
}

- (id)invoke:(NSString*)command args:(NSDictionary*)args {
  Kind kind = _spec->kind;

  if ([command isEqualToString:@"plugin:event|listen"]) {
    NSDictionary* target = base::apple::ObjCCast<NSDictionary>(args[@"target"]);
    NSString* target_kind = base::apple::ObjCCast<NSString>(target[@"kind"]);
    NSString* label = base::apple::ObjCCast<NSString>(target[@"label"]);
    NSString* event = base::apple::ObjCCast<NSString>(args[@"event"]);
    NSNumber* handler = FiniteNumber(args[@"handler"]);
    const bool own_target = [target_kind isEqualToString:@"Any"] ||
                            (([target_kind isEqualToString:@"AnyLabel"] ||
                              [target_kind isEqualToString:@"Window"] ||
                              [target_kind isEqualToString:@"WebviewWindow"]) &&
                             [label isEqualToString:_spec->label]);
    if (!own_target || !event || !handler ||
        handler.doubleValue != handler.intValue || handler.intValue <= 0 ||
        _subscriptions.count >= 64 || _subscriptions[handler] ||
        ![EventNames(kind) containsObject:event]) {
      return nil;
    }
    _subscriptions[handler] = event;
    if ([event isEqualToString:@"overlay-draw-shape"]) {
      NSArray* pending = _latest[@"draw-shapes"];
      [_latest removeObjectForKey:@"draw-shapes"];
      for (id shape in pending) {
        [self sendEvent:event payload:shape];
      }
    }
    return handler;
  }
  if ([command isEqualToString:@"plugin:event|unlisten"]) {
    NSNumber* id_number = FiniteNumber(args[@"eventId"]);
    NSString* event = base::apple::ObjCCast<NSString>(args[@"event"]);
    if (!id_number || ![_subscriptions[id_number] isEqualToString:event]) {
      return nil;
    }
    [_subscriptions removeObjectForKey:id_number];
    return NSNull.null;
  }

  NSString* window_label = base::apple::ObjCCast<NSString>(args[@"label"]);
  if ([window_label isEqualToString:_spec->label]) {
    if (kind == Kind::kOrb &&
        [command isEqualToString:@"plugin:window|start_dragging"] &&
        _panel.visible &&
        (NSApp.currentEvent.type == NSEventTypeLeftMouseDragged ||
         NSApp.currentEvent.type == NSEventTypeLeftMouseDown) &&
        NSApp.currentEvent.window == _panel) {
      [_panel performWindowDragWithEvent:NSApp.currentEvent];
      return NSNull.null;
    }
    if (kind == Kind::kHud) {
      const double scale = _panel.backingScaleFactor;
      if ([command isEqualToString:@"plugin:window|is_visible"]) {
        return @(_panel.visible);
      }
      if ([command isEqualToString:@"plugin:window|scale_factor"]) {
        return @(scale);
      }
      if ([command isEqualToString:@"plugin:window|outer_position"]) {
        NSRect frame = _panel.frame;
        NSRect primary = NSScreen.screens.firstObject.frame;
        return @{
          @"x" : @(NSMinX(frame) * scale),
          @"y" : @((NSMaxY(primary) - NSMaxY(frame)) * scale)
        };
      }
    }
  }

  switch (kind) {
    case Kind::kHud:
      if ([command isEqualToString:@"hide_overlay"]) {
        [self hide];
        return NSNull.null;
      }
      if ([command isEqualToString:@"get_hud_expanded"]) {
        return @(_expanded);
      }
      if ([command isEqualToString:@"set_hud_expanded"]) {
        if (!_wantsVisible) {
          return nil;
        }
        NSNumber* expanded = Boolean(args[@"expanded"]);
        if (!expanded) {
          return nil;
        }
        _expanded = expanded.boolValue;
        [_panel setFrame:FrameFor(*_spec, _screen, _expanded, _notifyHeight,
                                  _anchor)
                 display:YES];
        [self show];
        [self sendEvent:@"hud-window-mode" payload:expanded];
        return NSNull.null;
      }
      if ([command isEqualToString:@"take_screen_ask_capture"]) {
        return NSNull.null;
      }
      break;
    case Kind::kDraw:
      if ([command isEqualToString:@"take_overlay_draw_shapes"]) {
        NSArray* shapes = _latest[@"draw-shapes"] ?: @[];
        [_latest removeObjectForKey:@"draw-shapes"];
        return shapes;
      }
      if ([command isEqualToString:@"take_tutor_overlay_status"]) {
        return _latest[@"tutor-overlay-status"] ?: NSNull.null;
      }
      break;
    case Kind::kAssist:
      if ([command isEqualToString:@"get_contextual_assist_display"]) {
        return _latest[@"contextual-assist-display"] ?: @{@"display" : @"chip"};
      }
      if ([command isEqualToString:@"get_contextual_assist_target"]) {
        return _latest[@"contextual-assist-target"] ?: NSNull.null;
      }
      if ([command isEqualToString:@"hide_contextual_assist"]) {
        [self hide];
        return NSNull.null;
      }
      if ([command isEqualToString:@"set_contextual_assist_expanded"]) {
        NSNumber* expanded = Boolean(args[@"expanded"]);
        if (!expanded) {
          return nil;
        }
        _expanded = expanded.boolValue;
        _panel.admitsKey = _expanded;
        [_panel setFrame:FrameFor(*_spec, _screen, _expanded, _notifyHeight,
                                  _anchor)
                 display:YES];
        if (_wantsVisible && _expanded) {
          [_panel makeKeyWindow];
        } else if (!_expanded) {
          [self stopTakingKeys];
        }
        return NSNull.null;
      }
      break;
    case Kind::kNotify:
      if ([command isEqualToString:@"get_app_theme"]) {
        return _latest[@"app-theme-changed"] ?: NSNull.null;
      }
      if ([command isEqualToString:@"get_notifications_enabled"]) {
        return _latest[@"notifications-enabled-changed"] ?: @YES;
      }
      if ([command isEqualToString:@"resize_notify_overlay"]) {
        NSNumber* height = FiniteNumber(args[@"height"]);
        if (!height || height.doubleValue <= 0) {
          return nil;
        }
        _notifyHeight = std::max(1.0, height.doubleValue);
        [_panel setFrame:FrameFor(*_spec, _screen, _expanded, _notifyHeight,
                                  _anchor)
                 display:YES];
        return NSNull.null;
      }
      if ([command isEqualToString:@"hide_notify_overlay"]) {
        [self hide];
        return NSNull.null;
      }
      if ([command isEqualToString:@"show_notify_overlay"]) {
        [self show];
        return NSNull.null;
      }
      if ([command isEqualToString:@"set_notify_overlay_focusable"]) {
        NSNumber* focusable = Boolean(args[@"focusable"]);
        if (!focusable) {
          return nil;
        }
        if (_wantsVisible && focusable.boolValue) {
          _panel.admitsKey = YES;
        } else {
          [self stopTakingKeys];
        }
        return NSNull.null;
      }
      break;
    case Kind::kPicker:
      if ([command isEqualToString:@"cancel_screen_region_selection"]) {
        _selection.clear();
        [self hide];
        return NSNull.null;
      }
      if ([command isEqualToString:@"complete_screen_region_selection"]) {
        return [self takePickerSelection:args];
      }
      break;
    case Kind::kOrb:
      if ([command isEqualToString:@"get_orb_presentation"]) {
        return _latest[@"orb://presentation"] ?: @{
          @"revision" : @0,
          @"mode" : @"resting",
          @"duration_ms" : @0,
          @"notch" : @NO,
          @"docked" : @YES,
          @"notch_width_points" : @0,
          @"notch_height_points" : @0,
          @"voice_visible" : @YES
        };
      }
      if ([command isEqualToString:@"get_orb_snapshot"]) {
        // Rejection uses OrbSurface's own idle snapshot.
        return _latest[@"orb://phase"];
      }
      if ([command isEqualToString:@"orb_tutor_active"]) {
        return @[];
      }
      break;
    case Kind::kAttention:
      if (([command isEqualToString:@"plugin:window|close"] &&
           [window_label isEqualToString:_spec->label]) ||
          [command isEqualToString:
                       @"plugin:magician-attention|close_attention_window"]) {
        [self hide];
        return NSNull.null;
      }
      break;
  }
  return nil;
}

- (void)userContentController:(WKUserContentController*)controller
      didReceiveScriptMessage:(WKScriptMessage*)message
                 replyHandler:(void (^)(id, NSString*))reply {
  WKFrameInfo* frame = message.frameInfo;
  WKSecurityOrigin* origin = frame.securityOrigin;
  if (_disposed || !_committed || message.webView != _view ||
      !frame.isMainFrame ||
      ![origin.protocol isEqualToString:magican::helpers::kSurfaceScheme] ||
      ![origin.host isEqualToString:magican::helpers::kSurfaceHost] ||
      origin.port != 0 ||
      !magican::helpers::IsSurfaceDocument(frame.request.URL, _document) ||
      !magican::helpers::IsSurfaceDocument(_view.URL, _document)) {
    reply(nil, @"Desktop surface origin refused");
    return;
  }
  NSDictionary* body = base::apple::ObjCCast<NSDictionary>(message.body);
  NSString* command = base::apple::ObjCCast<NSString>(body[@"cmd"]);
  NSDictionary* args = base::apple::ObjCCast<NSDictionary>(body[@"args"]);
  id result = command && args ? [self invoke:command args:args] : nil;
  reply(result, result ? nil : @"Desktop surface command unavailable");
}
@end

namespace magican::helpers {

namespace {

NSMutableDictionary<NSString*, MagicanDesktopSurface*>*& Surfaces() {
  static NSMutableDictionary<NSString*, MagicanDesktopSurface*>* surfaces;
  return surfaces;
}

Message Failure(const Message& request, const char* code) {
  return {Message::Kind::kError,
          request.id,
          {},
          base::DictValue().Set("code", code)};
}

bool ValidLease(const std::string& lease) {
  return !lease.empty() && lease.size() <= 64 &&
         base::ContainsOnlyChars(lease, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKL"
                                        "MNOPQRSTUVWXYZ0123456789-_");
}

}  // namespace

Message HandleSurfaceRequest(const Message& request,
                             const SurfaceStateCallback& emit_state) {
  CHECK(NSThread.isMainThread);
  const auto& params = request.payload;
  const std::string* label = params.FindString("label");
  const std::string* lease_id = params.FindString("lease");
  if (!label || !lease_id || !ValidLease(*lease_id)) {
    return Failure(request, "invalid_surface");
  }
  NSString* window_label = base::SysUTF8ToNSString(*label);
  NSString* lease = base::SysUTF8ToNSString(*lease_id);
  const SurfaceSpec* spec = nullptr;
  for (const auto& candidate : kSurfaces) {
    if ([candidate.label isEqualToString:window_label]) {
      spec = &candidate;
      break;
    }
  }
  if (!spec) {
    return Failure(request, "invalid_surface");
  }

  MagicanDesktopSurface* surface = Surfaces()[window_label];
  if (request.name == "surface.acquire") {
    const std::string* owner = params.FindString("owner");
    if ((spec->kind == Kind::kDraw &&
         (!owner || (*owner != "stage" && *owner != "tutor"))) ||
        (spec->kind != Kind::kDraw && params.contains("owner"))) {
      return Failure(request, "invalid_surface_owner");
    }
    if (surface) {
      return Failure(request, "surface_owned");
    }
    if (spec->kind == Kind::kAttention && !AdmitAttention(params)) {
      return Failure(request, "attention_origin_refused");
    }
    double display = params.FindDouble("display").value_or(0);
    if (display < 0 || display > UINT32_MAX || std::trunc(display) != display ||
        (params.contains("display") && !params.FindDouble("display"))) {
      return Failure(request, "invalid_display");
    }
    NSScreen* screen = FindScreen(
        static_cast<CGDirectDisplayID>(display),
        spec->kind == Kind::kDraw || spec->kind == Kind::kNotify ||
            spec->kind == Kind::kOrb || spec->kind == Kind::kAttention);
    if (!screen) {
      return Failure(request, "display_unavailable");
    }
    if (!HasSurfaceAssets(spec->kind == Kind::kOrb)) {
      return Failure(request, "surface_assets_missing");
    }
    surface = [[MagicanDesktopSurface alloc] initWithSpec:*spec
                                                   screen:screen
                                                    lease:lease
                                                emitState:emit_state];
    if (!surface) {
      return Failure(request, "surface_unavailable");
    }
    if (!Surfaces()) {
      Surfaces() = [[NSMutableDictionary alloc] init];
    }
    Surfaces()[window_label] = surface;
    if (owner) {
      surface.drawOwner = base::SysUTF8ToNSString(*owner);
    }
    surface.browserPresented = YES;
    [surface show];
  } else if (!surface || ![surface.lease isEqualToString:lease]) {
    return Failure(request, "surface_lease_refused");
  } else if (request.name == "surface.release") {
    [surface dispose];
    [Surfaces() removeObjectForKey:window_label];
    return {Message::Kind::kResult, request.id, {}, {}};
  } else if (request.name == "surface.hide") {
    surface.browserPresented = NO;
    [surface hide];
  } else if (request.name == "surface.present") {
    if ([surface.state isEqualToString:@"failed"]) {
      return Failure(request, "surface_unavailable");
    }
    surface.browserPresented = YES;
    [surface show];
    if (spec->kind == Kind::kPicker) {
      [surface restartPicker];
    }
  } else if (request.name == "surface.blackboard") {
    auto enabled = params.FindBool("enabled");
    if (![surface.drawOwner isEqualToString:@"tutor"] || !enabled ||
        (*enabled && ![surface.state isEqualToString:@"visible"])) {
      return Failure(request, "invalid_blackboard");
    }
    [surface setBlackboard:*enabled];
  } else if (request.name == "surface.event") {
    const std::string* event = params.FindString("event");
    const base::Value* payload = params.Find("payload");
    if (!event || !payload ||
        ![surface acceptBrowserEvent:base::SysUTF8ToNSString(*event)
                             payload:JSONValue(*payload)]) {
      return Failure(request, "invalid_surface_event");
    }
  } else if (request.name != "surface.status") {
    return Failure(request, "unsupported_method");
  }
  return {Message::Kind::kResult, request.id, {}, [surface status]};
}

void CloseSurfaces() {
  CHECK(NSThread.isMainThread);
  for (MagicanDesktopSurface* surface in Surfaces().allValues) {
    [surface dispose];
  }
  Surfaces() = nil;
}

}  // namespace magican::helpers
