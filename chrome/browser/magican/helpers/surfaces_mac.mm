// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/surfaces_mac.h"

#include "chrome/browser/magican/helpers/coach_card_hit.h"
#include "chrome/browser/magican/helpers/tutor_coach_action.h"
#include "chrome/browser/magican/helpers/helper_appearance.h"

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <CoreFoundation/CoreFoundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <QuartzCore/QuartzCore.h>
#import <UserNotifications/UserNotifications.h>
#import <WebKit/WebKit.h>
#include <dispatch/dispatch.h>
#include <stdint.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/apple/foundation_util.h"
#include "base/base64.h"
#include "base/check.h"
#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "base/no_destructor.h"
#include "base/strings/escape.h"
#include "base/strings/string_util.h"
#include "base/strings/string_view_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/synchronization/atomic_flag.h"
#include "base/synchronization/lock.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/magican/helpers/assist_bridge.h"
#include "chrome/browser/magican/helpers/assist_target_mac.h"
#include "chrome/browser/magican/helpers/desktop_duties.h"
#include "chrome/browser/magican/helpers/notch_answer_queue.h"
#include "chrome/browser/magican/helpers/permission_preflight_mac.h"
#include "chrome/browser/magican/helpers/surface_assets_mac.h"
#import "chrome/browser/magican/helpers/surface_panel_mac.h"
#include "chrome/browser/magican/helpers/window_capture_mac.h"
#include "chrome/browser/magican/os/notifications.h"
#include "url/gurl.h"
#include "url/origin.h"
#include "ui/gfx/image/image_skia_util_mac.h"
#include "ui/gfx/paint_vector_icon.h"

#if defined(MAGICAN_HELPER_HAS_VOICE)
extern "C" size_t magican_draw_normalize(const uint8_t*,
                                         size_t,
                                         uint8_t*,
                                         size_t);
struct OrbMachine;
extern "C" OrbMachine* magican_orb_create();
extern "C" size_t magican_orb_apply(OrbMachine*,
                                    const uint8_t*,
                                    size_t,
                                    uint8_t*,
                                    size_t);
extern "C" void magican_orb_destroy(OrbMachine*);
struct OrbMachineDeleter {
  void operator()(OrbMachine* value) const { magican_orb_destroy(value); }
};
#endif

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
// Leave space for the 368 DIP paper card's shadow inside the host window.
constexpr CGFloat kAssistWindowWidth = 392;
constexpr CGFloat kOrbWidth = 40;
constexpr CGFloat kOrbHeight = 106;
constexpr CGFloat kComposerEarHeight = 56;
constexpr CGFloat kOrbDrawerWidth = 424;
constexpr CGFloat kOrbInboxMinHeight = 272;
constexpr CGFloat kOrbInboxMaxHeight = 560;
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

NSNumber* ReadBoolean(id value) {
  NSNumber* number = base::apple::ObjCCast<NSNumber>(value);
  return number &&
                 CFGetTypeID((__bridge CFTypeRef)number) == CFBooleanGetTypeID()
             ? number
             : nil;
}

constexpr double kNotchRunGlowMs = 5 * 60 * 1000;
constexpr NSUInteger kNotchCompletionLimit = 128;
constexpr NSUInteger kNotchRunAgentLimit = 4;
constexpr NSUInteger kNotchRunRowLimit = kNotchRunAgentLimit + 1;

double NotchRunNowMs() {
  return NSDate.date.timeIntervalSince1970 * 1000.0;
}

bool NotchRunWaiting(NSDictionary* item) {
  return [item[@"state"] isEqualToString:@"needs_you"] ||
         [item[@"waitingCount"] intValue] > 0;
}

bool NotchRunOverflow(NSDictionary* item) {
  return [item[@"id"] isEqualToString:@"overflow"];
}

// Match the shared RunsTree palette format before forwarding CSS to the Ear.
// Decimal parts are scaled to thousandths so the bounds are exact.
bool ReadNotchHslComponent(std::string_view& input,
                          int limit,
                          size_t max_decimals,
                          std::string_view suffix) {
  int whole = 0;
  size_t digits = 0;
  while (!input.empty() && base::IsAsciiDigit(input.front()) && digits < 3) {
    whole = whole * 10 + input.front() - '0';
    input.remove_prefix(1);
    ++digits;
  }
  if (digits == 0) {
    return false;
  }
  int thousandths = 0;
  if (input.starts_with('.')) {
    input.remove_prefix(1);
    digits = 0;
    int place = 100;
    while (!input.empty() && base::IsAsciiDigit(input.front()) &&
           digits < max_decimals) {
      thousandths += (input.front() - '0') * place;
      place /= 10;
      input.remove_prefix(1);
      ++digits;
    }
    if (digits == 0) {
      return false;
    }
  }
  if (whole * 1000 + thousandths > limit * 1000 ||
      !input.starts_with(suffix)) {
    return false;
  }
  input.remove_prefix(suffix.size());
  return true;
}

bool IsNotchRunColor(NSString* value) {
  if (!value || value.length > 28) {
    return false;
  }
  const std::string utf8 = base::SysNSStringToUTF8(value);
  std::string_view input(utf8);
  if (!input.starts_with("hsl(")) {
    return false;
  }
  input.remove_prefix(4);
  return ReadNotchHslComponent(input, 360, 3, " ") &&
         ReadNotchHslComponent(input, 100, 2, "% ") &&
         ReadNotchHslComponent(input, 100, 2, "%)") && input.empty();
}

bool LiveNotchRun(NSDictionary* item, double now, double viewed_at) {
  if ([item[@"state"] isEqualToString:@"done"]) {
    const double finished = [FiniteNumber(item[@"finishedAtMs"]) doubleValue];
    return finished > viewed_at && finished <= now &&
           now - finished < kNotchRunGlowMs;
  }
  if (NotchRunWaiting(item)) {
    return true;
  }
  if (NotchRunOverflow(item)) {
    return [ReadBoolean(item[@"working"]) boolValue];
  }
  return [item[@"state"] isEqualToString:@"working"];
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

// Keep `top_right` (the resting ear's corner) fixed. A panel that does not
// fit shrinks toward that corner. It does not slide the ear elsewhere.
NSRect AnchorTopRight(NSPoint top_right, NSSize size, NSRect room) {
  const CGFloat room_w = std::max<CGFloat>(0., top_right.x - NSMinX(room));
  const CGFloat room_h = std::max<CGFloat>(0., top_right.y - NSMinY(room));
  const CGFloat width = room_w > 0 ? std::min(size.width, room_w) : size.width;
  const CGFloat height =
      room_h > 0 ? std::min(size.height, room_h) : size.height;
  return NSMakeRect(top_right.x - width, top_right.y - height, width, height);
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
      const NSSize size =
          expanded ? NSMakeSize(kAssistWindowWidth, 520) : NSMakeSize(28, 28);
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
      return FitAt(frame,
                   NSMakePoint(NSMaxX(frame) - kOrbWidth,
                               station_top - kOrbHeight),
                   NSMakeSize(kOrbWidth, kOrbHeight));
    case Kind::kAttention: {
      const NSSize size = NSMakeSize(480, 640);
      return FitAt(work,
                   NSMakePoint(NSMaxX(frame) - kOrbWidth - size.width,
                               station_top - 14 - size.height),
                   size);
    }
  }
}

pid_t g_browser_pid = 0;

void YieldToBrowser() {
  if (@available(macOS 14.0, *)) {
    NSRunningApplication* browser = [NSRunningApplication
        runningApplicationWithProcessIdentifier:g_browser_pid];
    if (browser && !browser.isTerminated &&
        [browser.bundleIdentifier isEqualToString:@"ai.magicbeans.magican"]) {
      [NSApp yieldActivationToApplication:browser];
    }
  }
}

NSString* const kThemeNotification = @"MagicanHelperThemeChanged";

NSDictionary* __strong& HelperTheme() {
  static NSDictionary* theme;
  return theme;
}

int& AppliedAppearanceRevision() {
  static int revision = 0;
  return revision;
}

NSArray<NSString*>* EventNames(Kind kind) {
  switch (kind) {
    case Kind::kHud:
      return @[
        @"overlay-focus-input", @"overlay-state", @"hud-window-mode",
        @"screen-ask-capture"
      ];
    case Kind::kDraw:
      return @[
        @"overlay-draw-shape", @"tutor-overlay-status",
        @"overlay-coach-step", @"overlay-explain-deeper-request",
        @"overlay-explain-test-me-request",
        @"overlay-replay-request", @"overlay-keep-showing-request"
      ];
    case Kind::kAssist:
      return @[
        @"contextual-assist-target", @"contextual-assist-display",
        @"contextual-assist-dismiss-request",
        @"contextual-assist-draft-delta"
      ];
    case Kind::kNotify:
      return @[
        @"notifications-enabled-changed", @"app-theme-changed",
        @"notch://answer", @"notch://arrival-unavailable"
      ];
    case Kind::kPicker:
      return @[ @"screen-region-picker-reset" ];
    case Kind::kOrb:
      return @[
        @"orb://phase", @"orb://presentation", @"orb://composer",
        @"orb://caption", @"orb://caption-clear", @"orb://audio-level",
        @"orb://ended", @"orb://intro", @"notch://inbox", @"notch://pointer",
        @"notch://report", @"notch://runs-select"
      ];
    case Kind::kAttention:
      return @[];
  }
}

bool AllowsEvent(Kind kind, NSString* event) {
  return [event isEqualToString:@"app-theme-changed"] ||
         [EventNames(kind) containsObject:event];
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

id JSONValue(base::ValueView value) {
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

namespace magican::helpers {
namespace {

class HelperNotifications final : public os::Notifications {
 public:
  explicit HelperNotifications(NSPanel* panel) : panel_(panel) {}

  os::OsAvailability Availability() const override {
    return os::OsAvailability::kSupported;
  }

  os::OsResult<void> SetVisible(bool visible) override {
    if (visible) {
      panel_.alphaValue = 1;
      panel_.ignoresMouseEvents = NO;
    } else {
      panel_.ignoresMouseEvents = YES;
      panel_.alphaValue = 0;
    }
    [panel_ orderFrontRegardless];
    return {};
  }

 private:
  NSPanel* const panel_;
};

bool PublishNotchSummary(NSString* command, NSDictionary* args);
void UpdateNeedsYouNotification(bool pending);
id CurrentNeedsYouArrival();
void OnNeedsYouArrivalUnavailable(NSDictionary* arrival);
void RetryUndeliveredNeedsYouNotification(NSString* attempt);
bool QueueNotchAnswer(NSDictionary* args,
                      bool from_system_notification = false);
void ClearNotchPublisher(bool retire_document = false);
id GetNotchInbox();
id DrainNotchAnswers();
std::optional<std::string> CommitNotchOpen(NSString* id,
                                           NSString* attempt,
                                           bool system_notifications_enabled);
void ExpireNotchAnswer(NSString* item, NSString* attempt);

// Main-thread request identity, independent of the staged attachment's ID.
// Keep it even when the HUD has not been constructed yet.
struct ScreenCapturePresentation {
  std::string id;
  std::string hud_lease;

  bool Matches(std::string_view request_id, std::string_view lease) const {
    return !id.empty() && id == request_id && hud_lease == lease;
  }

  bool Take(std::string_view request_id, std::string_view lease) {
    if (!Matches(request_id, lease)) {
      return false;
    }
    *this = {};
    return true;
  }
};

ScreenCapturePresentation& PendingScreenPresentation() {
  static base::NoDestructor<ScreenCapturePresentation> pending;
  return *pending;
}

void ShowScreenCaptureFailure(std::string_view code) {
  NSScreen* screen = FindScreen(0, false);
  if (!screen) {
    return;
  }
  NSString* message = @"Screen capture failed. Try again.";
  if (code == "screen_capture_unsupported") {
    message = @"Screen Ask and Region require macOS 14 or later.";
  } else if (code == "screen_recording_unavailable") {
    message = @"Allow Magican Desktop Helper in Screen Recording settings.";
  } else if (code == "display_unavailable") {
    message = @"The capture display is no longer available.";
  } else if (code == "screen_staging_failed") {
    message = @"Couldn’t send the screen capture to Magician.";
  }

  const NSRect work = screen.visibleFrame;
  const CGFloat width = std::min<CGFloat>(388, NSWidth(work));
  const NSRect frame = NSMakeRect(NSMidX(work) - width / 2,
                                 NSMaxY(work) - 94, width, 60);
  auto* panel = [MagicanSurfacePanel nonactivatingPanelWithContentRect:frame];
  NSTextField* label = [NSTextField wrappingLabelWithString:message];
  label.frame = NSInsetRect(NSMakeRect(0, 0, width, 60), 16, 10);
  panel.level = NSFloatingWindowLevel;
  panel.backgroundColor = NSColor.windowBackgroundColor;
  panel.ignoresMouseEvents = YES;
  [panel.contentView addSubview:label];
  [panel orderFrontRegardless];
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 4 * NSEC_PER_SEC),
                 dispatch_get_main_queue(), ^{
    [panel close];
  });
}

void EmitScreenCaptureFailure(
    const base::RepeatingCallback<void(Message)>& emit,
    const std::string& lease,
    const std::string& id,
    std::string_view error) {
  emit.Run({Message::Kind::kEvent, 0, "screen.capture.failed",
            base::DictValue()
                .Set("capture_id", id)
                .Set("lease", lease)
                .Set("error", error)});
}

using LocalScreenCancellation = base::RefCountedData<base::AtomicFlag>;

void EmitScreenCapture(const std::string& lease,
                       const std::string& id,
                       const base::RepeatingCallback<void(Message)>& emit,
                       os::OsResult<os::WindowCapture> capture) {
  if (!capture) {
    EmitScreenCaptureFailure(emit, lease, id,
                             HasScreenRecordingGrant()
                                 ? "screen_capture_failed"
                                 : "screen_recording_unavailable");
    return;
  }
  const auto& encoded = capture->base64;
  for (size_t offset = 0; offset < encoded.size();
       offset += kCaptureChunkBytes) {
    auto part = encoded.substr(offset, kCaptureChunkBytes);
    auto params = base::DictValue()
                      .Set("capture_id", id)
                      .Set("lease", lease)
                      .Set("offset", static_cast<int>(offset))
                      .Set("done", offset + part.size() == encoded.size())
                      .Set("base64", std::move(part));
    if (offset == 0) {
      params.Set("metadata", std::move(capture->metadata));
    }
    emit.Run(
        {Message::Kind::kEvent, 0, "screen.capture.chunk", std::move(params)});
  }
}

void CaptureScreenForHud(
    NSScreen* screen,
    CGRect source,
    const std::string& lease,
    const std::string& id,
    const base::RepeatingCallback<void(Message)>& emit,
    scoped_refptr<LocalScreenCancellation> cancellation = nullptr) {
  const auto display = DisplayId(screen);
  auto may_capture =
      cancellation
          ? base::BindRepeating(
                [](const scoped_refptr<LocalScreenCancellation>& state) {
                  return !state->data.IsSet();
                },
                cancellation)
          : base::RepeatingCallback<bool()>();
  CaptureHelperDisplay(
      display, CGDisplayBounds(display), source, screen.backingScaleFactor,
      base::BindOnce(
          [](std::string lease, std::string id,
             base::RepeatingCallback<void(Message)> emit,
             scoped_refptr<LocalScreenCancellation> cancellation,
             os::OsResult<os::WindowCapture> capture) {
            if (!cancellation) {
              EmitScreenCapture(lease, id, emit, std::move(capture));
              return;
            }
            auto result = base::MakeRefCounted<
                base::RefCountedData<os::OsResult<os::WindowCapture>>>(
                std::move(capture));
            dispatch_async(dispatch_get_main_queue(), ^{
              if (!cancellation->data.IsSet() &&
                  PendingScreenPresentation().Take(id, lease)) {
                EmitScreenCapture(lease, id, emit, std::move(result->data));
              }
            });
          },
          lease, id, emit, cancellation),
      std::move(may_capture));
}

}  // namespace

void NoteAssistMenuOpen(bool open);
}  // namespace magican::helpers

// The Draw panel is nonactivating outside blackboard mode.
@interface MagicanTutorTestMeButton : NSButton
@end

@implementation MagicanTutorTestMeButton
- (BOOL)acceptsFirstMouse:(NSEvent*)event {
  return YES;
}
@end

// AppKit's default window easing is not the design's --spring-gentle.
// Drive the real child window with the same piecewise-linear stops as the
// web token. The right edge stays attached to the ear, even on overshoot.
@interface MagicanNotchGentleAnimation : NSAnimation
- (instancetype)initWithPanel:(NSWindow*)panel
                   fromFrame:(NSRect)start
                     toFrame:(NSRect)target
                    maxWidth:(CGFloat)maxWidth;
- (void)finishImmediately;
@end

@implementation MagicanNotchGentleAnimation {
  __weak NSWindow* _window;
  NSRect _start;
  NSRect _target;
  CGFloat _maxWidth;
}

- (instancetype)initWithPanel:(NSWindow*)panel
                   fromFrame:(NSRect)start
                     toFrame:(NSRect)target
                    maxWidth:(CGFloat)maxWidth {
  if ((self = [super initWithDuration:0.56 animationCurve:NSAnimationLinear])) {
    _window = panel;
    _start = start;
    _target = target;
    _maxWidth = maxWidth;
    self.animationBlockingMode = NSAnimationNonblocking;
  }
  return self;
}

- (void)setCurrentProgress:(NSAnimationProgress)progress {
  [super setCurrentProgress:progress];
  NSWindow* window = _window;
  if (!window) return;
  struct Stop { double x; double y; };
  static constexpr Stop kStops[] = {{0, 0}, {.08, .12}, {.20, .45},
                                     {.34, .80}, {.48, .97}, {.62, 1.01},
                                     {1, 1}};
  const double t = std::clamp(static_cast<double>(progress), 0.0, 1.0);
  double value = 1;
  for (size_t i = 1; i < std::size(kStops); ++i) {
    if (t <= kStops[i].x) {
      const Stop& a = kStops[i - 1];
      const Stop& b = kStops[i];
      value = a.y + (b.y - a.y) * (t - a.x) / (b.x - a.x);
      break;
    }
  }
  const CGFloat width = std::min(_maxWidth, NSWidth(_start) +
      (NSWidth(_target) - NSWidth(_start)) * value);
  NSRect frame = _target;
  frame.origin.x = NSMaxX(_target) - width;
  frame.size.width = width;
  [window setFrame:frame display:YES];
  window.alphaValue = std::min(1.0, t * 4.0);
}

- (void)finishImmediately {
  [self stopAnimation];
  NSWindow* window = _window;
  if (window) {
    [window setFrame:_target display:YES];
    window.alphaValue = 1;
  }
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
@property(nonatomic) BOOL captureEnabled;
@property(nonatomic) BOOL attentionOnly;
- (instancetype)initWithSpec:(const SurfaceSpec&)spec
                      screen:(NSScreen*)screen
                       lease:(NSString*)lease
                   emitState:
                       (const magican::helpers::SurfaceStateCallback&)emitState;
- (BOOL)publishNotchInbox:(NSArray*)items count:(NSNumber*)count;
- (BOOL)canDeliverNeedsYouNotification;
- (void)show;
- (void)hide;
- (void)hideWithState:(NSString*)state;
- (void)updateAmbientVisibility;
- (void)releaseTutorAudioFocus;
- (void)setSurfaceState:(NSString*)state;
- (void)restartPicker;
- (void)armPickerCapture:(const std::string&)captureId
                   lease:(const std::string&)lease
            localPreview:(BOOL)localPreview;
- (BOOL)settleLocalPicker:(const std::string&)captureId
                    lease:(const std::string&)lease
                    allow:(BOOL)allow;
- (void)stopTakingKeys;
- (void)failNavigation;
- (void)dispose;
- (void)setBlackboard:(BOOL)blackboard;
- (void)setCoachCardRect:(NSDictionary*)args;
- (void)setDrawTextInput:(BOOL)editing;
- (void)releaseDrawTextInput;
- (void)setTutorDepthRects:(NSArray*)rects;
- (BOOL)setTutorTestMeControl:(NSDictionary*)args;
- (void)clearTutorTestMeControl;
- (void)activateTutorTestMe:(NSButton*)sender;
- (void)updateCoachHit;
- (void)startCoachHitTimer;
- (void)stopCoachHitTimer;
- (void)sendEvent:(NSString*)event payload:(id)payload;
- (BOOL)acceptBrowserEvent:(NSString*)event payload:(id)payload;
- (BOOL)acceptCoachStep:(const base::DictValue&)step;
- (BOOL)drawBatch:(const base::DictValue&)batch;
- (void)placeAssist:(const base::DictValue&)body
       presentation:(NSString*)presentation;
- (void)insertContextualText:(NSString*)text
                       reply:(void (^)(id, NSString*))reply;
- (void)finishInsert:(BOOL)ok
              reason:(NSString*)reason
         returnFocus:(BOOL)returnFocus;
- (void)abortInsert;
- (BOOL)finishAssist:(const base::DictValue&)payload;
- (void)dismissAssistPresentation;
- (void)finishCapture:(const base::DictValue&)payload;
- (void)startCapture:(NSDictionary*)args reply:(void (^)(id, NSString*))reply;
- (void)setEventEmitter:
    (const base::RepeatingCallback<void(magican::helpers::Message)>&)emitEvent;
- (BOOL)applyOrbAction:(const base::DictValue&)action;
- (base::DictValue)orbTrayState;
- (BOOL)isComposerVoiceEar;
- (void)applyOrbComposer:(const base::DictValue&)presentation;
- (void)addOrbComposerAnchor:(base::DictValue&)payload;
- (BOOL)applyOrbTrayCommand:(std::string_view)command expected:(bool)expected;
- (void)presentOrb:(NSString*)mode;
- (void)setOrbDock:(double)dock;
- (NSRect)orbDockBase;
- (NSRect)orbFrameForMode:(NSString*)mode;
- (BOOL)beginOrbDrag;
- (void)trackOrbMouseEvent:(NSEvent*)event;
- (void)updateOrbDragAtY:(CGFloat)pointerY;
- (BOOL)sendOrbControl:(NSString*)command;
- (BOOL)forwardShellCommand:(NSString*)command
                       args:(NSDictionary*)args
                      reply:(void (^)(id, NSString*))reply;
- (void)finishShellCommand:(NSString*)request ok:(BOOL)ok;
- (void)requestNotchRead:(NSDictionary*)args
                   reply:(void (^)(id, NSString*))reply;
- (void)acceptNotchReadPart:(const base::DictValue&)part;
- (void)finishNotchRead:(NSString*)key result:(NSDictionary*)result;
- (NSString*)holdAssistReply:(NSMutableDictionary<NSString*, id>*)replies
                       reply:(void (^)(id, NSString*))reply
                       event:(const char*)event
                     payload:(base::DictValue)payload;
- (void)replyLocalCatalog:(void (^)(id, NSString*))reply;
- (void)requestAssistCatalog:(void (^)(id, NSString*))reply;
- (void)requestAssistConfig:(void (^)(id, NSString*))reply;
- (void)requestAssistData:(base::DictValue)payload
                    reply:(void (^)(id, NSString*))reply;
- (void)saveAssistSelection:(NSDictionary*)args
                      reply:(void (^)(id, NSString*))reply;
- (void)finishAssistData:(NSString*)request data:(id)data;
- (void)retireAssistData;
- (void)finishAssistCatalog:(NSString*)request states:(id)states;
- (void)finishAssistConfig:(NSString*)request ok:(BOOL)ok config:(id)config;
- (BOOL)assistMenuOpen;
- (void)showAssistChip:(const base::DictValue&)body;
- (void)hideAssistChip;
- (void)updateNotchRuns:(NSArray*)runs;
- (void)updateNotchRunProjection:(NSArray*)runs
                     completions:(NSDictionary*)rows
                    scopeRevision:(NSNumber*)scopeRevision;
- (void)updateNotchCompletions:(NSDictionary*)rows
                 scopeRevision:(NSNumber*)scopeRevision;
- (void)showNotchCompletion:(NSDictionary*)run;
- (void)publishNotchCompletionBadge:(BOOL)visible;
- (void)closeNotchCompletion;
- (BOOL)notchCompletionUsesStill;
- (void)showNotchNeedsYou:(NSDictionary*)run;
- (void)publishNotchNeedsYouBadge:(BOOL)visible;
- (void)closeNotchNeedsYou;
- (void)retireNotchNeedsYouForRunsOpen;
- (BOOL)notchNeedsYouUsesStill;
- (void)resetNotchRuns;
- (void)updateNotchInbox:(NSArray*)items count:(NSNumber*)count;
- (void)updateNotchOrbVisibility;
- (void)clearDockedCaption;
- (BOOL)showDockedCaption;
- (base::DictValue)status;
@end

@implementation MagicanDesktopSurface {
#if defined(MAGICAN_HELPER_HAS_VOICE)
  std::unique_ptr<OrbMachine, OrbMachineDeleter> _orb;
#endif
  std::optional<bool> _trayVoiceVisible;
  std::optional<bool> _ambientVisible;
  uint64_t _orbRevision;
  std::optional<double> _orbDock;
  id _orbMouseMonitor;
  std::optional<CGFloat> _orbPressY;
  std::optional<CGFloat> _orbDragOriginY;
  BOOL _orbDragMoved;
  BOOL _composerEnabled;
  BOOL _inboxOpen;
  BOOL _runsOpen;
  BOOL _orbActionsOpen;
  BOOL _runLabelOpen;
  CGFloat _inboxHeight;
  NSArray* _notchRuns;
  double _notchRunsViewedAt;
  dispatch_source_t _notchRunsExpiry;
  uint64_t _notchRunsExpiryRevision;
  uint64_t _notchRunsOwnerRevision;
  uint64_t _notchRunLabelRevision;
  NSSet<NSString*>* _notchWaitingRuns;
  NSMutableSet<NSString*>* _notchActedNeedsYouRuns;
  BOOL _notchNeedsYouBadgeVisible;
  MagicanSurfacePanel* _notchNeedsYouPanel;
  NSDictionary* _notchNeedsYouRun;
  base::TimeTicks _notchNeedsYouStarted;
  MagicanSurfacePanel* _notchCompletionPanel;
  MagicanNotchGentleAnimation* _notchCompletionAnimation;
  NSDictionary* _notchCompletionRun;
  base::TimeTicks _notchCompletionStarted;
  NSSet<NSString*>* _notchWorkingRuns;
  NSMutableOrderedSet<NSString*>* _notchSeenCompletions;
  NSNumber* _notchCompletionScopeRevision;
  NSNumber* _notchCount;
  BOOL _reducedMotion;
  NSString* _notchCompletionMotion;
  raw_ptr<const SurfaceSpec> _spec;
  base::RepeatingCallback<void(magican::helpers::Message)> _emitEvent;
  std::string _captureId;
  void (^_captureReply)(id, NSString*);
  NSDictionary* _pendingScreenCapture;
  std::string _pickerCaptureId;
  std::string _pickerCaptureLease;
  BOOL _pickerLocalPreview;
  std::optional<CGRect> _pickerLocalRegion;
  scoped_refptr<magican::helpers::LocalScreenCancellation>
      _pickerLocalCancellation;
  CGRect _pickerLocalDisplayBounds;
  uint64_t _drawGeneration;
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
  BOOL _tutorFocus;
  int64_t _lastCoachSequence;
  NSMutableDictionary<NSNumber*, NSString*>* _subscriptions;
  NSMutableDictionary<NSString*, id>* _latest;
  NSMutableDictionary<NSString*, id>* _shellReplies;
  NSMutableDictionary<NSString*, id>* _notchReadReplies;
  NSMutableDictionary<NSString*, NSMutableData*>* _notchReadBodies;
  NSMutableDictionary<NSString*, id>* _catalogReplies;
  NSMutableDictionary<NSString*, id>* _configReplies;
  NSMutableDictionary<NSString*, id>* _assistDataReplies;
  NSString* _assistCaptureTarget;
  NSString* _assistCaptureId;
  NSString* _assistPresentation;
  NSString* _assistRequest;
  void (^_assistReply)(id, NSString*);
  std::optional<magican::helpers::InsertionTarget> _boundTarget;
  BOOL _inserting;
  NSUInteger _insertGeneration;
  // Tickets this surface still holds. The transaction also lives on the
  // ticket, so a recreated surface waits for that restore.
  NSUInteger _pasteTickets;
  void (^_insertReply)(id, NSString*);
  base::DictValue _selection;
  magican::helpers::SurfaceStateCallback _emitState;
  NSUInteger _blackboardGeneration;
  BOOL _dockedCaptionVisible;
  uint64_t _dockedCaptionGeneration;
  BOOL _coachCardActive;
  base::DictValue _visibleCoachStep;
  // Keyboard focus lent to a text field on the Draw card.
  BOOL _drawTextInput;
  magican::helpers::CoachPageRect _coachPageRect;
  std::vector<magican::helpers::CoachPageRect> _tutorDepthRects;
  MagicanTutorTestMeButton* _tutorTestMeButton;
  NSString* _tutorTestMeInstallId;
  dispatch_source_t _coachHitTimer;
}

- (void)setEventEmitter:
    (const base::RepeatingCallback<void(magican::helpers::Message)>&)emitEvent {
  _emitEvent = emitEvent;
}

- (void)startCapture:(NSDictionary*)args reply:(void (^)(id, NSString*))reply {
  using namespace magican::helpers;
  if (!self.captureEnabled || !_panel.visible || _captureReply ||
      !HasScreenRecordingGrant()) {
    reply(
        nil,
        self.captureEnabled
            ? @"Check Magican Desktop Helper’s Screen Recording grant in setup."
            : @"Helper screen capture is unavailable.");
    return;
  }
  const auto pid = HelperCapture().FrontmostWindowOwner();
  if (!pid.has_value()) {
    reply(nil, @"No capturable window was frontmost.");
    return;
  }
  NSString* session = base::apple::ObjCCast<NSString>(args[@"sessionId"]);
  if (session.length > 128) {
    reply(nil, @"Invalid capture session.");
    return;
  }
  NSString* captureSession = [session
      stringByTrimmingCharactersInSet:NSCharacterSet
                                          .whitespaceAndNewlineCharacterSet];
  _captureId = base::Uuid::GenerateRandomV4().AsLowercaseString();
  const auto id = _captureId;
  _captureReply = [reply copy];
  [self hide];
  __weak MagicanDesktopSurface* weakSelf = self;
  dispatch_after(
      dispatch_time(DISPATCH_TIME_NOW, 200 * NSEC_PER_MSEC),
      dispatch_get_main_queue(), ^{
        MagicanDesktopSurface* surface = weakSelf;
        if (!surface || surface->_captureId != id) {
          return;
        }
        HelperCapture().CaptureFrontWindow(
            *pid,
            base::BindOnce(^(
                magican::os::OsResult<magican::os::WindowCapture> result) {
              auto frame = base::MakeRefCounted<base::RefCountedData<
                  magican::os::OsResult<magican::os::WindowCapture>>>(
                  std::move(result));
              dispatch_async(dispatch_get_main_queue(), ^{
                MagicanDesktopSurface* target = weakSelf;
                if (!target || target->_captureId != id) {
                  return;
                }
                if (!frame->data) {
                  [target
                      finishCapture:base::DictValue().Set("capture_id", id)];
                  return;
                }
                auto& capture = *frame->data;
                if (captureSession.length) {
                  capture.metadata.Set("session_id",
                                       base::SysNSStringToUTF8(captureSession));
                }
                const auto& encoded = capture.base64;
                for (size_t offset = 0; offset < encoded.size();
                     offset += kCaptureChunkBytes) {
                  auto part = encoded.substr(offset, kCaptureChunkBytes);
                  auto payload =
                      base::DictValue()
                          .Set("capture_id", id)
                          .Set("lease", base::SysNSStringToUTF8(target.lease))
                          .Set("offset", static_cast<int>(offset))
                          .Set("done", offset + part.size() == encoded.size())
                          .Set("base64", std::move(part));
                  if (offset == 0) {
                    payload.Set("metadata", std::move(capture.metadata));
                  }
                  target->_emitEvent.Run({Message::Kind::kEvent, 0,
                                          "hud.capture.chunk",
                                          std::move(payload)});
                }
              });
            }));
      });
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 35 * NSEC_PER_SEC),
                 dispatch_get_main_queue(), ^{
                   MagicanDesktopSurface* surface = weakSelf;
                   if (surface) {
                     [surface
                         finishCapture:base::DictValue().Set("capture_id", id)];
                   }
                 });
}

- (void)finishCapture:(const base::DictValue&)payload {
  const auto* id = payload.FindString("capture_id");
  if (!_captureReply || !id || *id != _captureId) {
    return;
  }
  auto reply = _captureReply;
  _captureId.clear();
  _captureReply = nil;
  if (!_disposed && _browserPresented) {
    [self show];
  }
  const auto* capture = payload.Find("capture");
  reply(capture ? JSONValue(*capture) : nil,
        capture ? nil : @"Could not attach the captured window.");
}

@synthesize lease = _lease;
@synthesize panel = _panel;
@synthesize state = _state;
@synthesize blackboard = _blackboard;
@synthesize drawOwner = _drawOwner;
@synthesize browserPresented = _browserPresented;
@synthesize captureEnabled = _captureEnabled;
@synthesize attentionOnly = _attentionOnly;

- (instancetype)initWithSpec:(const SurfaceSpec&)spec
                      screen:(NSScreen*)screen
                       lease:(NSString*)lease
                   emitState:(const magican::helpers::SurfaceStateCallback&)
                                 emitState {
  if (!(self = [super init])) {
    return nil;
  }
  _spec = &spec;
  _shellReplies = [[NSMutableDictionary alloc] init];
  _notchReadReplies = [[NSMutableDictionary alloc] init];
  _notchReadBodies = [[NSMutableDictionary alloc] init];
  _catalogReplies = [[NSMutableDictionary alloc] init];
  _configReplies = [[NSMutableDictionary alloc] init];
  _assistDataReplies = [[NSMutableDictionary alloc] init];
#if defined(MAGICAN_HELPER_HAS_VOICE)
  if (spec.kind == Kind::kOrb) {
    _orb.reset(magican_orb_create());
  }
#endif
  _screen = screen;
  _lease = [lease copy];
  _emitState = emitState;
  _state = @"pending";
  _anchor = NSEvent.mouseLocation;
  _initialScreenFrame = screen.frame;
  _initialScreenScale = screen.backingScaleFactor;
  _notifyHeight = 1;
  _inboxHeight = kOrbInboxMinHeight;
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
  if (spec.kind == Kind::kOrb || spec.kind == Kind::kAttention) {
    _view.underPageBackgroundColor = NSColor.clearColor;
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

  _panel = [MagicanSurfacePanel
      nonactivatingPanelWithContentRect:FrameFor(spec, screen, false, 1,
                                                 _anchor)];
  _panel.admitsKey = spec.key;
  _panel.delegate = self;
  _panel.contentView = _view;
  _panel.opaque = NO;
  _panel.backgroundColor = NSColor.clearColor;
  _panel.hasShadow = NO;
  _panel.level = spec.level;
  _panel.floatingPanel = YES;
  _panel.hidesOnDeactivate = NO;
  _panel.ignoresMouseEvents =
      spec.kind == Kind::kDraw || spec.kind == Kind::kNotify;
  if (spec.kind == Kind::kOrb || spec.kind == Kind::kAttention) {
    _panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                NSWindowCollectionBehaviorFullScreenAuxiliary |
                                NSWindowCollectionBehaviorStationary |
                                NSWindowCollectionBehaviorIgnoresCycle;
  }
  if (spec.kind == Kind::kOrb) {
    __weak MagicanDesktopSurface* weak_surface = self;
    _orbMouseMonitor = [NSEvent
        addLocalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown |
                                             NSEventMaskLeftMouseDragged |
                                             NSEventMaskLeftMouseUp
                                     handler:^NSEvent*(NSEvent* event) {
                                       [weak_surface trackOrbMouseEvent:event];
                                       return event;
                                     }];
  }
  [NSNotificationCenter.defaultCenter
      addObserver:self
         selector:@selector(screenParametersChanged:)
             name:NSApplicationDidChangeScreenParametersNotification
           object:nil];
  [NSNotificationCenter.defaultCenter addObserver:self
                                         selector:@selector(helperThemeChanged:)
                                             name:kThemeNotification
                                           object:nil];
  [_view loadRequest:[NSURLRequest requestWithURL:_document]];
  return self;
}

- (BOOL)applyOrbAction:(const base::DictValue&)action {
#if defined(MAGICAN_HELPER_HAS_VOICE)
  if (!_orb) {
    return NO;
  }
  const auto input = base::WriteJson(action);
  if (!input) {
    return NO;
  }
  const auto bytes = base::as_byte_span(*input);
  std::array<uint8_t, 4096> output;
  const size_t size = magican_orb_apply(_orb.get(), bytes.data(), bytes.size(),
                                        output.data(), output.size());
  if (size == 0 || size > output.size()) {
    return NO;
  }
  auto snapshot = base::JSONReader::ReadDict(
      base::as_string_view(base::span(output).first(size)),
      base::JSON_PARSE_RFC);
  if (!snapshot) {
    return NO;
  }
  NSDictionary* previous = _latest[@"orb://phase"];
  const auto revision = snapshot->FindInt("revision");
  if (!previous || !revision ||
      [previous[@"revision"] unsignedLongLongValue] !=
          static_cast<uint64_t>(*revision)) {
    return
        [self acceptBrowserEvent:@"orb://phase"
                         payload:JSONValue(base::Value(std::move(*snapshot)))];
  }
  return YES;
#else
  return NO;
#endif
}

- (NSRect)orbDockBase {
  const NSRect work = _screen.visibleFrame;
  NSRect base = FrameFor(*_spec, _screen, false, 0, {});
  if (_composerEnabled && !_attentionOnly) {
    base.origin.y = NSMaxY(base) - kComposerEarHeight;
    base.size.height = kComposerEarHeight;
  }
  const CGFloat travel = std::max(0., NSHeight(work) - NSHeight(base));
  const CGFloat offset = _orbDock
                             ? *_orbDock * travel
                             : std::clamp(NSMinY(base) - NSMinY(work), 0., travel);
  base.origin.y = NSMinY(work) + offset;
  return base;
}

- (NSRect)orbFrameForMode:(NSString*)mode {
  const BOOL expanded = ![mode isEqualToString:@"resting"];
  const NSRect work = _screen.visibleFrame;
  const NSRect base = [self orbDockBase];
  const NSPoint ear = NSMakePoint(NSMaxX(base), NSMaxY(base));
  if ([mode isEqualToString:@"spotlight"]) {
    // Open from the ear. Do not carry the window to the display center.
    return AnchorTopRight(ear,
                          NSMakeSize(std::min<CGFloat>(568, NSWidth(work)),
                                     std::min<CGFloat>(580, NSHeight(work))),
                          work);
  }
  const bool drawer = _inboxOpen || _runsOpen || _orbActionsOpen;
  if (expanded || drawer) {
    const CGFloat width = expanded ? 604 : kOrbDrawerWidth;
    const CGFloat drawer_height =
        _inboxOpen ? _inboxHeight : 312;
    const CGFloat height = expanded ? 364 : drawer_height;
    return AnchorTopRight(ear, NSMakeSize(width, height), work);
  }
  // A short, passive caption borrows width from the ear. It never presents
  // or activates a browser window and leaves existing drawer sizing in charge.
  const CGFloat caption_width = _dockedCaptionVisible ? 286 : NSWidth(base);
  const CGFloat caption_height = _dockedCaptionVisible ? 56 : NSHeight(base);
  if (_notchRuns.count) {
    const bool compact =
        [_notchRuns.firstObject objectForKey:@"waitingCount"] != nil;
    const NSUInteger rows = std::min(_notchRuns.count, kNotchRunRowLimit);
    const CGFloat stack_height = compact ? 28 + 21 * (rows - 1) : 28 * rows;
    const CGFloat height = std::max<CGFloat>(
        caption_height, (_attentionOnly ? 0 : 42) + 40 + stack_height);
    const CGFloat width = _runLabelOpen
                              ? std::max<CGFloat>(238, caption_width)
                              : caption_width;
    return AnchorTopRight(ear, NSMakeSize(width, height), work);
  }
  if (_composerEnabled && !_attentionOnly && _notchCount.intValue > 0) {
    return AnchorTopRight(ear, NSMakeSize(caption_width, kOrbHeight), work);
  }
  return _dockedCaptionVisible
             ? AnchorTopRight(ear, NSMakeSize(caption_width, caption_height), work)
             : base;
}

- (void)presentOrb:(NSString*)mode {
  const BOOL expanded = ![mode isEqualToString:@"resting"];
  if (expanded) {
    _orbPressY.reset();
    _orbDragOriginY.reset();
    _orbActionsOpen = NO;
  }
  const NSRect frame = [self orbFrameForMode:mode];
  bool runs_waiting = false;
  for (NSDictionary* item in _notchRuns) {
    runs_waiting |= NotchRunWaiting(item);
  }
  if (expanded || _inboxOpen || _runsOpen || _orbActionsOpen || _runLabelOpen ||
      runs_waiting || _notchCount.intValue > 0 ||
      !NSEqualRects(frame, _panel.frame)) {
    [self closeNotchCompletion];
  }
  if (!NSEqualRects(frame, _panel.frame)) {
    // AppKit animates a window from its origin. A panel open then slides
    // the ear across the screen before the frame settles. The ear's corner
    // is already the anchor of `frame`, so place that rect at once.
    [NSAnimationContext beginGrouping];
    NSAnimationContext.currentContext.duration = 0;
    [_panel setFrame:frame display:YES animate:NO];
    [NSAnimationContext endGrouping];
  }
  [self acceptBrowserEvent:@"orb://presentation"
                   payload:@{
                     @"revision" : @(++_orbRevision),
                     @"mode" : mode,
                     @"duration_ms" : @(_reducedMotion ? 0 : 180),
                     @"double_click_interval_ms" :
                         @(NSEvent.doubleClickInterval * 1000),
                     @"docked" : @(!expanded),
                     @"notch" : @NO,
                     @"notch_width_points" : @0,
                     @"notch_height_points" : @0,
                     @"voice_visible" : @(!_attentionOnly),
                     @"caption_revision" : @(_dockedCaptionVisible ? _dockedCaptionGeneration : 0),
                     @"inbox_open" : @(_inboxOpen || _runsOpen),
                     @"runs_panel_open" : @(_runsOpen),
                     @"actions_open" : @(_orbActionsOpen),
                     @"attention_count" : _notchCount ?: @0,
                     @"runs_owner_revision" : @(_notchRunLabelRevision),
                     @"runs_waiting" : @(runs_waiting),
                     @"runs" : _notchRuns ?: @[]
                   }];
}

- (void)clearDockedCaption {
  if (!_dockedCaptionVisible) {
    return;
  }
  _dockedCaptionVisible = NO;
  ++_dockedCaptionGeneration;
  [self presentOrb:_latest[@"orb://presentation"][@"mode"] ?: @"resting"];
}

- (BOOL)showDockedCaption {
  if (_attentionOnly || !_committed || !_browserPresented || _disposed ||
      !_panel.visible || _inboxOpen || _runsOpen || _orbActionsOpen ||
      ![_latest[@"orb://presentation"][@"mode"] isEqualToString:@"resting"] ||
      ![_subscriptions.allValues containsObject:@"orb://caption"]) {
    return NO;
  }
  _dockedCaptionVisible = YES;
  const uint64_t generation = ++_dockedCaptionGeneration;
  [self presentOrb:@"resting"];
  __weak MagicanDesktopSurface* weak = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 6 * NSEC_PER_SEC),
                 dispatch_get_main_queue(), ^{
                   MagicanDesktopSurface* surface = weak;
                   if (surface && !surface->_disposed &&
                       surface->_dockedCaptionGeneration == generation) {
                     [surface clearDockedCaption];
                   }
                 });
  return YES;
}

- (BOOL)beginOrbDrag {
  if (!_orbPressY || _orbDragOriginY || !_panel.visible ||
      !(NSEvent.pressedMouseButtons & 1) ||
      ![_latest[@"orb://presentation"][@"mode"] isEqualToString:@"resting"]) {
    return NO;
  }
  // Window size varies with the runs strip and drawers. Store motion from
  // the fixed resting geometry, where the saved dock fraction is applied.
  _orbDragOriginY = NSMinY([self orbDockBase]);
  _orbDragMoved = NO;
  [self updateOrbDragAtY:NSEvent.mouseLocation.y];
  return YES;
}

- (void)updateOrbDragAtY:(CGFloat)pointerY {
  if (!_orbPressY || !_orbDragOriginY) {
    return;
  }
  const NSRect work = _screen.visibleFrame;
  const CGFloat travel = NSHeight(work) - NSHeight([self orbDockBase]);
  const CGFloat delta = pointerY - *_orbPressY;
  if (travel <= 0 || (!_orbDragMoved && std::abs(delta) <= 0.5)) {
    return;
  }
  _orbDragMoved = YES;
  _orbDock = std::clamp((*_orbDragOriginY + delta - NSMinY(work)) / travel,
                        0., 1.);
  const NSRect frame = [self orbFrameForMode:@"resting"];
  if (!NSEqualRects(frame, _panel.frame)) {
    [_panel setFrame:frame display:YES];
  }
}

- (void)trackOrbMouseEvent:(NSEvent*)event {
  if (event.type == NSEventTypeLeftMouseDown) {
    _orbDragOriginY.reset();
    _orbPressY.reset();
    if (event.window == _panel && _browserPresented && _panel.visible) {
      const NSPoint press = [_panel convertPointToScreen:event.locationInWindow];
      if (_composerEnabled && !_attentionOnly) {
        // The live-work stack can make this panel taller. Its rows belong to
        // live work. Only a press in the visible voice ear can move the dock.
        const NSRect frame = _panel.frame;
        const NSRect ear = NSMakeRect(NSMaxX(frame) - kOrbWidth,
                                      NSMaxY(frame) - kComposerEarHeight,
                                      kOrbWidth, kComposerEarHeight);
        if (!NSPointInRect(press, ear)) {
          return;
        }
      }
      _orbPressY = press.y;
    }
    return;
  }
  if (_orbDragOriginY) {
    // Use screen coordinates. Each drag event can move the window before the
    // next queued mouse event is delivered.
    [self updateOrbDragAtY:NSEvent.mouseLocation.y];
  }
  if (event.type == NSEventTypeLeftMouseUp) {
    const bool save = _orbDragOriginY && _orbDragMoved && _orbDock;
    _orbPressY.reset();
    _orbDragOriginY.reset();
    if (save && _emitEvent) {
      _emitEvent.Run({magican::helpers::Message::Kind::kEvent, 0,
                      "voice.orb.control",
                      base::DictValue()
                          .Set("lease", base::SysNSStringToUTF8(_lease))
                          .Set("command", "orb_dock_placement")
                          .Set("dock_y", *_orbDock)});
    }
  }
}

- (void)resetNotchRuns {
  [self closeNotchCompletion];
  [self closeNotchNeedsYou];
  [self publishNotchNeedsYouBadge:NO];
  _notchNeedsYouBadgeVisible = NO;
  _notchWaitingRuns = nil;
  _notchActedNeedsYouRuns = [[NSMutableSet alloc] init];
  _notchWorkingRuns = nil;
  _notchSeenCompletions = nil;
  _notchCompletionScopeRevision = nil;
  _runLabelOpen = NO;
  ++_notchRunLabelRevision;
  ++_notchRunsOwnerRevision;
  _notchRunsViewedAt = 0;
  [self updateNotchRuns:@[]];
}

- (void)updateNotchRuns:(NSArray*)runs {
  const uint64_t revision = ++_notchRunsExpiryRevision;
  if (_notchRunsExpiry) {
    dispatch_source_cancel(_notchRunsExpiry);
    _notchRunsExpiry = nil;
  }
  const double now = NotchRunNowMs();
  double next_expiry = kNotchRunGlowMs + 1;
  NSMutableArray* live = [[NSMutableArray alloc] initWithCapacity:runs.count];
  for (NSDictionary* item in runs) {
    if (!LiveNotchRun(item, now, _notchRunsViewedAt)) {
      continue;
    }
    [live addObject:item];
    if ([item[@"state"] isEqualToString:@"done"]) {
      const double finished = [item[@"finishedAtMs"] doubleValue];
      next_expiry = std::min(next_expiry, finished + kNotchRunGlowMs - now);
    }
  }
  _notchRuns = [live copy];
  NSMutableSet<NSString*>* waiting = [[NSMutableSet alloc] init];
  NSDictionary* newest_waiting = nil;
  for (NSDictionary* item in _notchRuns) {
    if (!NotchRunWaiting(item)) {
      continue;
    }
    NSString* run_id = base::apple::ObjCCast<NSString>(item[@"id"]);
    if (!run_id.length) {
      continue;
    }
    [waiting addObject:run_id];
    if (_notchWaitingRuns && ![_notchWaitingRuns containsObject:run_id] &&
        ![_notchActedNeedsYouRuns containsObject:run_id]) {
      newest_waiting = item;
    }
  }
  for (NSString* old_id in _notchWaitingRuns) {
    if (![waiting containsObject:old_id]) {
      [_notchActedNeedsYouRuns removeObject:old_id];
    }
  }
  const bool first_waiting_snapshot = _notchWaitingRuns == nil;
  _notchWaitingRuns = [waiting copy];
  bool has_unacted_waiting = false;
  for (NSString* run_id in waiting) {
    if (![_notchActedNeedsYouRuns containsObject:run_id]) {
      has_unacted_waiting = true;
      break;
    }
  }
  if (has_unacted_waiting) {
    if (!_notchNeedsYouBadgeVisible) {
      _notchNeedsYouBadgeVisible = YES;
      if (!newest_waiting || first_waiting_snapshot) {
        _notchNeedsYouStarted = base::TimeTicks::Now();
        [self publishNotchNeedsYouBadge:YES];
      }
    }
    if (newest_waiting && !first_waiting_snapshot) {
      _notchNeedsYouStarted = base::TimeTicks::Now();
      [self publishNotchNeedsYouBadge:YES];
      NSString* mode = _latest[@"orb://presentation"][@"mode"] ?: @"resting";
      if ([mode isEqualToString:@"resting"]) {
        [self showNotchNeedsYou:newest_waiting];
      }
    }
  } else if (_notchNeedsYouBadgeVisible) {
    _notchNeedsYouBadgeVisible = NO;
    [self publishNotchNeedsYouBadge:NO];
    [self closeNotchNeedsYou];
  }
  if (next_expiry <= kNotchRunGlowMs) {
    const int64_t delay = std::max<int64_t>(1, std::ceil(next_expiry));
    __weak MagicanDesktopSurface* weak = self;
    _notchRunsExpiry = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0,
                                              dispatch_get_main_queue());
    dispatch_source_set_timer(
        _notchRunsExpiry,
        dispatch_time(DISPATCH_TIME_NOW, delay * NSEC_PER_MSEC),
        DISPATCH_TIME_FOREVER, NSEC_PER_MSEC);
    dispatch_source_set_event_handler(_notchRunsExpiry, ^{
      MagicanDesktopSurface* surface = weak;
      if (surface && !surface->_disposed &&
          surface->_notchRunsExpiryRevision == revision) {
        [surface updateNotchRuns:surface->_notchRuns];
      }
    });
    dispatch_resume(_notchRunsExpiry);
  }
  if (_notchRuns.count == 0) {
    _runsOpen = NO;
    _runLabelOpen = NO;
  }
  NSString* mode = _latest[@"orb://presentation"][@"mode"] ?: @"resting";
  [self presentOrb:mode];
  [self updateNotchOrbVisibility];
}

- (void)updateNotchRunProjection:(NSArray*)runs
                     completions:(NSDictionary*)rows
                    scopeRevision:(NSNumber*)scopeRevision {
  if (scopeRevision != _notchCompletionScopeRevision &&
      ![scopeRevision isEqual:_notchCompletionScopeRevision]) {
    _runLabelOpen = NO;
    ++_notchRunLabelRevision;
  }
  [self updateNotchRuns:runs];
  [self updateNotchCompletions:rows scopeRevision:scopeRevision];
}

- (void)updateNotchCompletions:(NSDictionary*)rows
                 scopeRevision:(NSNumber*)scopeRevision {
  if (!scopeRevision ||
      ![_notchCompletionScopeRevision isEqual:scopeRevision]) {
    [self publishNotchCompletionBadge:NO];
    [self closeNotchCompletion];
    _notchWorkingRuns = nil;
    _notchSeenCompletions = [[NSMutableOrderedSet alloc] init];
    _notchCompletionScopeRevision = scopeRevision;
  }
  NSString* shown_id = _notchCompletionRun[@"id"];
  if (shown_id && ![rows[shown_id] isEqual:_notchCompletionRun]) {
    [self closeNotchCompletion];
  }
  const double now = NotchRunNowMs();
  NSMutableSet<NSString*>* working = [[NSMutableSet alloc] init];
  NSDictionary* newest = nil;
  for (NSString* run_id in rows) {
    NSDictionary* row = rows[run_id];
    NSNumber* finished_at = row[@"finishedAtMs"];
    if (!finished_at) {
      [working addObject:run_id];
      continue;
    }
    if (![_notchWorkingRuns containsObject:run_id] ||
        [_notchSeenCompletions containsObject:run_id] ||
        finished_at.doubleValue > now ||
        finished_at.doubleValue <= _notchRunsViewedAt ||
        now - finished_at.doubleValue >= kNotchRunGlowMs) {
      continue;
    }
    [_notchSeenCompletions addObject:run_id];
    if (_notchSeenCompletions.count > kNotchCompletionLimit) {
      [_notchSeenCompletions removeObjectAtIndex:0];
    }
    if (finished_at.doubleValue > [newest[@"finishedAtMs"] doubleValue]) {
      newest = row;
    }
  }
  // An initial or replayed snapshot cannot establish a working-to-done edge.
  _notchWorkingRuns = [working copy];
  NSString* mode = _latest[@"orb://presentation"][@"mode"] ?: @"resting";
  if (newest && [mode isEqualToString:@"resting"]) {
    [self showNotchCompletion:newest];
  }
}

- (void)showNotchCompletion:(NSDictionary*)run {
  if (!_browserPresented || !_committed || _disposed || !_panel.visible ||
      _notchNeedsYouBadgeVisible ||
      _inboxOpen || _runsOpen || _orbActionsOpen || _runLabelOpen ||
      _orbPressY || _notchCount.intValue > 0) {
    return;
  }
  for (NSDictionary* item in _notchRuns) {
    if (NotchRunWaiting(item)) {
      return;
    }
  }
  NSString* title =
      [run[@"title"] stringByTrimmingCharactersInSet:
                         NSCharacterSet.whitespaceAndNewlineCharacterSet];
  const NSRect work = _screen.visibleFrame;
  const CGFloat right = NSMinX(_panel.frame) - 4;
  const CGFloat width = std::min<CGFloat>(250, right - NSMinX(work));
  constexpr CGFloat kHeight = 34;
  if (!title.length || width < 96 || NSHeight(work) < kHeight) {
    return;
  }

  [self closeNotchCompletion];
  const CGFloat top = std::clamp(NSMaxY(_panel.frame), NSMinY(work) + kHeight,
                                 NSMaxY(work));
  const NSRect frame = NSMakeRect(right - width, top - kHeight, width, kHeight);
  auto* panel = [MagicanSurfacePanel nonactivatingPanelWithContentRect:frame];
  panel.level = _panel.level;
  panel.collectionBehavior = _panel.collectionBehavior;
  [panel configureNotchCompletionShape];
  panel.hasShadow = YES;
  panel.ignoresMouseEvents = YES;
  NSImage* star_image = NSImageFromImageSkia(
      gfx::CreateVectorIcon(kMagicanStarIcon, 16, SK_ColorBLACK));
  [star_image setTemplate:YES];
  NSImageView* star = [NSImageView imageViewWithImage:star_image];
  star.frame = NSMakeRect(9, 9, 16, 16);
  star.imageScaling = NSImageScaleProportionallyUpOrDown;
  star.contentTintColor = NSColor.labelColor;
  [panel.contentView addSubview:star];
  NSTextField* label = [NSTextField
      labelWithString:[NSString stringWithFormat:@"Run finished · %@", title]];
  label.maximumNumberOfLines = 1;
  label.lineBreakMode = NSLineBreakByTruncatingTail;
  label.frame = NSMakeRect(31, 8, width - 39, kHeight - 16);
  label.autoresizingMask = NSViewWidthSizable;
  [panel.contentView addSubview:label];
  _notchCompletionPanel = panel;
  _notchCompletionRun = run;
  _notchCompletionStarted = base::TimeTicks::Now();

  const bool still = [self notchCompletionUsesStill];
  const bool calm = [_notchCompletionMotion isEqualToString:@"calm"];
  if (!still) {
    const CGFloat start_width = calm ? width - 8 : 40;
    const NSRect start =
        NSMakeRect(right - start_width, top - kHeight, start_width, kHeight);
    [panel setFrame:start display:NO];
    panel.alphaValue = 0;
  }
  [_panel addChildWindow:panel ordered:NSWindowAbove];
  if (!still && calm) {
    [NSAnimationContext
        runAnimationGroup:^(NSAnimationContext* context) {
          context.duration = 0.32;
          // --ease-settle: Calm has no spring overshoot.
          context.timingFunction = [CAMediaTimingFunction
              functionWithControlPoints:0.22 :1.0 :0.36 :1.0];
          [panel.animator setFrame:frame display:YES];
          panel.animator.alphaValue = 1;
        }
        completionHandler:nil];
  } else if (!still) {
    _notchCompletionAnimation = [[MagicanNotchGentleAnimation alloc]
        initWithPanel:panel fromFrame:panel.frame toFrame:frame
             maxWidth:right - NSMinX(work)];
    [_notchCompletionAnimation startAnimation];
  }

  __weak MagicanDesktopSurface* weak = self;
  __weak MagicanSurfacePanel* weak_panel = panel;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2600 * NSEC_PER_MSEC),
                 dispatch_get_main_queue(), ^{
    MagicanDesktopSurface* surface = weak;
    MagicanSurfacePanel* shown = weak_panel;
    if (!surface || !shown || surface->_notchCompletionPanel != shown) {
      return;
    }
    if ([surface notchCompletionUsesStill]) {
      [surface publishNotchCompletionBadge:YES];
      [surface closeNotchCompletion];
      return;
    }
    // A delayed main loop must not leave the entrance live during the exit.
    [surface->_notchCompletionAnimation stopAnimation];
    surface->_notchCompletionAnimation = nil;
    [NSAnimationContext
        runAnimationGroup:^(NSAnimationContext* context) {
          context.duration = 0.22;
          // --ease-exit: leave faster than the entrance.
          context.timingFunction = [CAMediaTimingFunction
              functionWithControlPoints:0.4 :0.0 :1.0 :1.0];
          shown.animator.alphaValue = 0;
        }
        completionHandler:^{
          MagicanDesktopSurface* current = weak;
          if (current && current->_notchCompletionPanel == shown) {
            [current publishNotchCompletionBadge:YES];
            [current closeNotchCompletion];
          }
        }];
  });
}

- (void)showNotchNeedsYou:(NSDictionary*)run {
  if (!_browserPresented || !_committed || _disposed || !_panel.visible ||
      _inboxOpen || _runsOpen || _orbActionsOpen || _runLabelOpen ||
      _orbPressY || _notchCount.intValue > 0) {
    return;
  }
  NSString* title = base::apple::ObjCCast<NSString>(run[@"title"]);
  title = [title stringByTrimmingCharactersInSet:
                     NSCharacterSet.whitespaceAndNewlineCharacterSet];
  if (!title.length) {
    title = @"A run is waiting";
  }
  const NSRect work = _screen.visibleFrame;
  const CGFloat right = NSMinX(_panel.frame) - 4;
  const CGFloat width = std::min<CGFloat>(320, right - NSMinX(work));
  constexpr CGFloat kHeight = 36;
  if (width < 110 || NSHeight(work) < kHeight) {
    return;
  }

  [self closeNotchNeedsYou];
  [self closeNotchCompletion];
  const CGFloat top = std::clamp(NSMaxY(_panel.frame), NSMinY(work) + kHeight,
                                 NSMaxY(work));
  const NSRect frame = NSMakeRect(right - width, top - kHeight, width, kHeight);
  auto* panel = [MagicanSurfacePanel nonactivatingPanelWithContentRect:frame];
  panel.level = _panel.level;
  panel.collectionBehavior = _panel.collectionBehavior;
  [panel configureNotchCompletionShape];
  panel.hasShadow = YES;
  panel.ignoresMouseEvents = YES;

  NSImage* star_image = NSImageFromImageSkia(
      gfx::CreateVectorIcon(kMagicanStarIcon, 16, SK_ColorBLACK));
  [star_image setTemplate:YES];
  NSImageView* star = [NSImageView imageViewWithImage:star_image];
  star.frame = NSMakeRect(9, 10, 16, 16);
  star.imageScaling = NSImageScaleProportionallyUpOrDown;
  star.contentTintColor = [NSColor colorWithSRGBRed:245.0 / 255.0
                                              green:165.0 / 255.0
                                               blue:36.0 / 255.0
                                              alpha:1.0];
  [panel.contentView addSubview:star];
  NSTextField* label = [NSTextField
      labelWithString:[NSString stringWithFormat:@"Magican needs you · %@",
                                                 title]];
  label.maximumNumberOfLines = 1;
  label.lineBreakMode = NSLineBreakByTruncatingTail;
  label.frame = NSMakeRect(31, 9, width - 39, kHeight - 18);
  label.autoresizingMask = NSViewWidthSizable;
  [panel.contentView addSubview:label];
  _notchNeedsYouPanel = panel;
  _notchNeedsYouRun = run;
  if (_notchNeedsYouStarted.is_null()) {
    _notchNeedsYouStarted = base::TimeTicks::Now();
  }

  const bool still = [self notchNeedsYouUsesStill];
  if (!still) {
    const NSRect start = NSMakeRect(right - 40, top - kHeight, 40, kHeight);
    [panel setFrame:start display:NO];
    panel.alphaValue = 0;
  }
  [_panel addChildWindow:panel ordered:NSWindowAbove];
  if (!still) {
    [NSAnimationContext
        runAnimationGroup:^(NSAnimationContext* context) {
          context.duration = 0.35;
          context.timingFunction = [CAMediaTimingFunction
              functionWithControlPoints:0.22 :1.0 :0.36 :1.0];
          [panel.animator setFrame:frame display:YES];
          panel.animator.alphaValue = 1;
        }
        completionHandler:nil];
  }

  __weak MagicanDesktopSurface* weak = self;
  __weak MagicanSurfacePanel* weak_panel = panel;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2600 * NSEC_PER_MSEC),
                 dispatch_get_main_queue(), ^{
    MagicanDesktopSurface* surface = weak;
    MagicanSurfacePanel* shown = weak_panel;
    if (!surface || !shown || surface->_notchNeedsYouPanel != shown) {
      return;
    }
    if ([surface notchNeedsYouUsesStill]) {
      [surface closeNotchNeedsYou];
      return;
    }
    [NSAnimationContext
        runAnimationGroup:^(NSAnimationContext* context) {
          context.duration = 0.22;
          context.timingFunction = [CAMediaTimingFunction
              functionWithControlPoints:0.4 :0.0 :1.0 :1.0];
          shown.animator.alphaValue = 0;
        }
        completionHandler:^{
          MagicanDesktopSurface* current = weak;
          if (current && current->_notchNeedsYouPanel == shown) {
            [current closeNotchNeedsYou];
          }
        }];
  });
}

- (void)publishNotchNeedsYouBadge:(BOOL)visible {
  if (!_emitEvent || _spec->kind != Kind::kOrb || !_browserPresented ||
      !_committed || _disposed || !_lease.length) {
    return;
  }
  auto payload = base::DictValue()
                     .Set("lease", base::SysNSStringToUTF8(_lease))
                     .Set("visible", visible == YES)
                     .Set("needsYou", true);
  if (visible) {
    if (_notchNeedsYouStarted.is_null()) {
      return;
    }
    payload.Set("startedTicksUs", static_cast<double>(
                                      _notchNeedsYouStarted.since_origin()
                                          .InMicroseconds()));
  }
  _emitEvent.Run({magican::helpers::Message::Kind::kEvent, 0,
                  "desktop.notch.badge", std::move(payload)});
}

- (void)closeNotchNeedsYou {
  if (_notchNeedsYouPanel) {
    [_panel removeChildWindow:_notchNeedsYouPanel];
    [_notchNeedsYouPanel close];
    _notchNeedsYouPanel = nil;
  }
  _notchNeedsYouRun = nil;
  _notchNeedsYouStarted = base::TimeTicks();
}

- (void)retireNotchNeedsYouForRunsOpen {
  if (!_notchActedNeedsYouRuns) {
    _notchActedNeedsYouRuns = [[NSMutableSet alloc] init];
  }
  [_notchActedNeedsYouRuns addObjectsFromArray:_notchWaitingRuns.allObjects];
  if (_notchNeedsYouBadgeVisible) {
    _notchNeedsYouBadgeVisible = NO;
    [self publishNotchNeedsYouBadge:NO];
  }
  [self closeNotchNeedsYou];
}

- (BOOL)notchNeedsYouUsesStill {
  return _reducedMotion ||
         [_notchCompletionMotion isEqualToString:@"still"] ||
         NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
}

- (void)publishNotchCompletionBadge:(BOOL)visible {
  if (!_emitEvent || _spec->kind != Kind::kOrb || !_browserPresented ||
      !_committed || _disposed || !_lease.length) return;
  auto payload = base::DictValue()
                     .Set("lease", base::SysNSStringToUTF8(_lease))
                     .Set("visible", visible == YES);
  if (visible) {
    if (_notchCompletionStarted.is_null()) return;
    payload.Set("startedTicksUs", static_cast<double>(
        _notchCompletionStarted.since_origin().InMicroseconds()));
  }
  _emitEvent.Run({magican::helpers::Message::Kind::kEvent, 0,
                  "desktop.notch.badge", std::move(payload)});
}

- (void)closeNotchCompletion {
  [_notchCompletionAnimation stopAnimation];
  _notchCompletionAnimation = nil;
  if (_notchCompletionPanel) {
    [_panel removeChildWindow:_notchCompletionPanel];
    [_notchCompletionPanel close];
    _notchCompletionPanel = nil;
  }
  _notchCompletionRun = nil;
  _notchCompletionStarted = base::TimeTicks();
}

- (BOOL)notchCompletionUsesStill {
  return _reducedMotion || [_notchCompletionMotion isEqualToString:@"still"] ||
         NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
}

- (void)updateNotchInbox:(NSArray*)items count:(NSNumber*)count {
  _notchCount = count;
  [self acceptBrowserEvent:@"notch://inbox" payload:@{@"items" : items}];
  NSString* mode = _latest[@"orb://presentation"][@"mode"] ?: @"resting";
  [self presentOrb:mode];
  [self updateNotchOrbVisibility];
}

- (void)updateNotchOrbVisibility {
  if (!_attentionOnly || !_browserPresented) {
    return;
  }
  if (_notchCount.intValue > 0 || _notchRuns.count) {
    [self show];
  } else {
    _inboxOpen = _runsOpen = _orbActionsOpen = _runLabelOpen = NO;
    [self hide];
  }
}

- (void)setOrbDock:(double)dock {
  if (std::isfinite(dock) && dock >= 0 && dock <= 1) {
    _orbDock = dock;
    [self presentOrb:@"resting"];
  }
}

- (void)addOrbComposerAnchor:(base::DictValue&)payload {
  const NSRect base = [self orbDockBase];
  const CGRect display = CGDisplayBounds(DisplayId(_screen));
  payload.Set("anchor_x", static_cast<int>(std::round(NSMaxX(base))));
  payload.Set("anchor_y", static_cast<int>(std::round(CGRectGetMinY(display) +
                                                      NSMaxY(_screen.frame) -
                                                      NSMaxY(base))));
}

- (BOOL)isComposerVoiceEar {
  return _composerEnabled && !_attentionOnly;
}

- (void)applyOrbComposer:(const base::DictValue&)presentation {
  const auto enabled = presentation.FindBool("enabled");
  const auto dictate = presentation.FindBool("dictate");
  const auto active = presentation.FindBool("active");
  const auto speaking = presentation.FindBool("speaking");
  const auto* resting_face = presentation.FindString("resting_face");
  if (!enabled || !dictate || !active || !speaking) {
    return;
  }
  const BOOL enabledChanged = _composerEnabled != *enabled;
  _composerEnabled = *enabled;
  if (enabledChanged) {
    [self presentOrb:_latest[@"orb://presentation"][@"mode"] ?: @"resting"];
    if ([self isComposerVoiceEar] && !_wantsVisible) {
      [self show];
    }
  }
  NSString* face = @"orb";
  if (resting_face && (*resting_face == "chat" || *resting_face == "globe" ||
                       *resting_face == "tutor" || *resting_face == "orb")) {
    face = base::SysUTF8ToNSString(*resting_face);
  }
  NSDictionary* state = @{
    @"enabled" : @(_composerEnabled),
    @"dictate" : @(*dictate),
    @"active" : @(*active),
    @"speaking" : @(*speaking),
    @"resting_face" : face,
  };
  if (![_latest[@"orb://composer"] isEqual:state]) {
    [self acceptBrowserEvent:@"orb://composer" payload:state];
  }
}

- (base::DictValue)orbTrayState {
  NSDictionary* phase = _latest[@"orb://phase"];
  NSString* state = base::apple::ObjCCast<NSString>(phase[@"state"]) ?: @"off";
  NSString* status =
      base::apple::ObjCCast<NSString>(phase[@"status"]) ?: @"Off";
  const bool armed =
      ![@[ @"off", @"ended", @"disarming" ] containsObject:state];
  const bool can_talk = [@[ @"armed", @"cooldown" ] containsObject:state];
  const bool can_pause = [@[
    @"armed", @"heard", @"connecting", @"listening", @"thinking", @"speaking",
    @"cooldown", @"hold_ready", @"recoverable_error", @"paused"
  ] containsObject:state];
  const bool visibility_locked = [self isComposerVoiceEar];
  auto result =
      base::DictValue()
          .Set("status", base::SysNSStringToUTF8(status))
          .Set("visible",
               visibility_locked
                   ? static_cast<bool>(_wantsVisible)
                   : _trayVoiceVisible.value_or(
                         [_latest[@"orb://presentation"][@"voice_visible"]
                             boolValue] ||
                         (!_latest[@"orb://presentation"] && _wantsVisible)))
          .Set("visibility_locked", visibility_locked)
          .Set("paused", static_cast<bool>([state isEqualToString:@"paused"]))
          .Set("armed", armed)
          .Set("can_talk", can_talk)
          .Set("can_pause", can_pause);
  [self addOrbComposerAnchor:result];
  return result;
}

- (BOOL)applyOrbTrayCommand:(std::string_view)command expected:(bool)expected {
  if (!_emitEvent || !_browserPresented || !_committed || _disposed) {
    return NO;
  }
  const auto state = [self orbTrayState];
  if (command == "toggle") {
    if ([self isComposerVoiceEar] || state.FindBool("visible") != expected) {
      return NO;
    }
    _trayVoiceVisible = !expected;
    if (*_trayVoiceVisible || _notchCount.intValue > 0 || _notchRuns.count) {
      [self show];
    } else {
      [self hide];
    }
    [self presentOrb:@"resting"];
    return YES;
  }
  NSString* operation = nil;
  if (command == "talk" && state.FindBool("can_talk") == true) {
    _trayVoiceVisible = true;
    [self show];
    [self presentOrb:@"resting"];
    operation = @"orb_start_conversation";
  } else if (command == "pause" && state.FindBool("can_pause") == true &&
             state.FindBool("paused") == expected) {
    operation = expected ? @"orb_resume" : @"orb_pause_one_hour";
  } else if (command == "arm" && state.FindBool("armed") == expected) {
    operation = expected ? @"orb_disarm" : @"orb_rearm";
  }
  if (!operation) {
    return NO;
  }
  // A menu gesture can operate the voice duty while its panel is hidden.
  _emitEvent.Run({magican::helpers::Message::Kind::kEvent, 0,
                  "voice.orb.control",
                  base::DictValue()
                      .Set("lease", base::SysNSStringToUTF8(_lease))
                      .Set("command", base::SysNSStringToUTF8(operation))});
  return YES;
}

- (BOOL)sendOrbControl:(NSString*)command {
  if (!_emitEvent || !_panel.visible || _disposed) {
    return NO;
  }
  _emitEvent.Run({magican::helpers::Message::Kind::kEvent, 0,
                  "voice.orb.control",
                  base::DictValue()
                      .Set("lease", base::SysNSStringToUTF8(_lease))
                      .Set("command", base::SysNSStringToUTF8(command))});
  return YES;
}

- (void)stopCoachHitTimer {
  if (!_coachHitTimer) {
    return;
  }
  dispatch_source_cancel(_coachHitTimer);
  _coachHitTimer = nil;
}

- (void)startCoachHitTimer {
  if (_coachHitTimer || _disposed) {
    return;
  }
  _coachHitTimer =
      dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0,
                             dispatch_get_main_queue());
  dispatch_source_set_timer(_coachHitTimer, dispatch_time(DISPATCH_TIME_NOW, 0),
                            NSEC_PER_SEC / 30, NSEC_PER_MSEC);
  __weak MagicanDesktopSurface* weak_surface = self;
  dispatch_source_set_event_handler(_coachHitTimer, ^{
    MagicanDesktopSurface* surface = weak_surface;
    if (surface && !surface->_disposed) {
      [surface updateCoachHit];
    }
  });
  dispatch_resume(_coachHitTimer);
}

- (void)setCoachCardRect:(NSDictionary*)args {
  if (_spec->kind != Kind::kDraw || _disposed) {
    return;
  }
  NSNumber* x = FiniteNumber(args[@"x"]);
  NSNumber* y = FiniteNumber(args[@"y"]);
  NSNumber* width = FiniteNumber(args[@"width"]);
  NSNumber* height = FiniteNumber(args[@"height"]);
  magican::helpers::CoachPageRect page;
  if (x && y && width && height) {
    page.x = x.doubleValue;
    page.y = y.doubleValue;
    page.width = width.doubleValue;
    page.height = height.doubleValue;
  }
  if (!magican::helpers::CoachPageRectUsable(page)) {
    _coachCardActive = NO;
    // The card that held the field is gone.
    [self releaseDrawTextInput];
    if (_tutorDepthRects.empty() && !_tutorTestMeButton) {
      [self stopCoachHitTimer];
    }
    [self updateCoachHit];
    return;
  }
  _coachPageRect = page;
  _coachCardActive = YES;
  [self startCoachHitTimer];
  [self updateCoachHit];
}

- (void)setDrawTextInput:(BOOL)editing {
  if (_spec->kind != Kind::kDraw || _disposed || _blackboard) {
    return;
  }
  if (!editing) {
    [self releaseDrawTextInput];
    return;
  }
  NSString* owner = self.drawOwner;
  const NSPoint window_point =
      [_panel convertPointFromScreen:NSEvent.mouseLocation];
  const NSPoint view_point = [_view convertPoint:window_point fromView:nil];
  magican::helpers::DrawTextInputGate gate;
  gate.shown =
      _browserPresented && _committed && _wantsVisible && _panel.visible;
  gate.tutor_or_stage =
      [owner isEqualToString:@"tutor"] || [owner isEqualToString:@"stage"];
  gate.blackboard = _blackboard;
  gate.card_active = _coachCardActive;
  gate.card = _coachPageRect;
  gate.pointer_x = view_point.x;
  gate.pointer_y = view_point.y;
  if (!magican::helpers::DrawTextInputAdmissible(gate)) {
    [self releaseDrawTextInput];
    return;
  }
  // The bridge asks only after a trusted click on an editable field, and the
  // pointer is still on the card. The panel keeps its nonactivating style.
  _drawTextInput = YES;
  _panel.admitsKey = YES;
  [_panel makeKeyWindow];
}

- (void)releaseDrawTextInput {
  if (!_drawTextInput) {
    return;
  }
  _drawTextInput = NO;
  if (!_blackboard) {
    [self stopTakingKeys];
  }
}

- (void)setTutorDepthRects:(NSArray*)rects {
  _tutorDepthRects.clear();
  if (rects.count <= 2) {
    for (id item in rects) {
      NSDictionary* rect = base::apple::ObjCCast<NSDictionary>(item);
      NSNumber* x = FiniteNumber(rect[@"x"]);
      NSNumber* y = FiniteNumber(rect[@"y"]);
      NSNumber* width = FiniteNumber(rect[@"width"]);
      NSNumber* height = FiniteNumber(rect[@"height"]);
      if (!x || !y || !width || !height) {
        continue;
      }
      const magican::helpers::CoachPageRect page{
          x.doubleValue, y.doubleValue, width.doubleValue, height.doubleValue};
      if (magican::helpers::CoachPageRectUsable(page) && page.width <= 180 &&
          page.height <= 48) {
        _tutorDepthRects.push_back(page);
      }
    }
  }
  if (_coachCardActive || !_tutorDepthRects.empty() || _tutorTestMeButton) {
    [self startCoachHitTimer];
  } else {
    [self stopCoachHitTimer];
  }
  [self updateCoachHit];
}

- (void)clearTutorTestMeControl {
  [_tutorTestMeButton removeFromSuperview];
  _tutorTestMeButton = nil;
  _tutorTestMeInstallId = nil;
  if (!_coachCardActive && _tutorDepthRects.empty()) {
    [self stopCoachHitTimer];
  }
  [self updateCoachHit];
}

- (BOOL)setTutorTestMeControl:(NSDictionary*)args {
  if (!args.count) {
    [self clearTutorTestMeControl];
    return YES;
  }
  NSString* owner = self.drawOwner;
  NSString* install_id = base::apple::ObjCCast<NSString>(args[@"installId"]);
  NSDictionary* rect = base::apple::ObjCCast<NSDictionary>(args[@"rect"]);
  NSNumber* x = FiniteNumber(rect[@"x"]);
  NSNumber* y = FiniteNumber(rect[@"y"]);
  NSNumber* width = FiniteNumber(rect[@"width"]);
  NSNumber* height = FiniteNumber(rect[@"height"]);
  const NSRect bounds = _view.bounds;
  if (!_browserPresented || !_panel.visible ||
      (![owner isEqualToString:@"tutor"] && ![owner isEqualToString:@"stage"]) ||
      args.count != 2 || !install_id.length || install_id.length > 128 ||
      rect.count != 4 || !x || !y || !width || !height ||
      width.doubleValue <= 0 || width.doubleValue > 180 ||
      height.doubleValue <= 0 || height.doubleValue > 48) {
    [self clearTutorTestMeControl];
    return NO;
  }
  const CGFloat top = y.doubleValue;
  const NSRect frame = NSMakeRect(
      NSMinX(bounds) + x.doubleValue,
      _view.isFlipped ? NSMinY(bounds) + top
                      : NSMaxY(bounds) - top - height.doubleValue,
      width.doubleValue, height.doubleValue);
  if (!NSContainsRect(bounds, frame)) {
    [self clearTutorTestMeControl];
    return NO;
  }
  if (![_tutorTestMeInstallId isEqualToString:install_id] ||
      !NSEqualRects(_tutorTestMeButton.frame, frame)) {
    [self clearTutorTestMeControl];
    auto* button = [[MagicanTutorTestMeButton alloc] initWithFrame:frame];
    button.title = @"Test me";
    button.bezelStyle = NSBezelStyleRounded;
    button.target = self;
    button.action = @selector(activateTutorTestMe:);
    [_view addSubview:button positioned:NSWindowAbove relativeTo:nil];
    _tutorTestMeButton = button;
    _tutorTestMeInstallId = [install_id copy];
  }
  [self startCoachHitTimer];
  [self updateCoachHit];
  return YES;
}

- (void)activateTutorTestMe:(NSButton*)sender {
  // A replacement has its own button, so an old mouse-up cannot use its id.
  if (sender != _tutorTestMeButton || !_tutorTestMeInstallId || !_panel.visible ||
      !_wantsVisible) {
    return;
  }
  [self sendEvent:@"overlay-explain-test-me-request"
          payload:@{@"installId" : _tutorTestMeInstallId}];
}

- (void)updateCoachHit {
  if (_spec->kind != Kind::kDraw || _disposed || !_panel) {
    return;
  }
  if (_blackboard) {
    _panel.ignoresMouseEvents = NO;
    return;
  }
  if ((!_coachCardActive && _tutorDepthRects.empty() && !_tutorTestMeButton) ||
      !_wantsVisible) {
    _panel.ignoresMouseEvents = YES;
    return;
  }
  const NSPoint screen = NSEvent.mouseLocation;
  const NSPoint window_point = [_panel convertPointFromScreen:screen];
  const NSPoint view_point = [_view convertPoint:window_point fromView:nil];
  const auto contains =
      [view_point](const magican::helpers::CoachPageRect& rect) {
        return magican::helpers::CoachCardContainsPoint(rect, view_point.x,
                                                        view_point.y);
      };
  const bool test_me_hit = _tutorTestMeButton &&
                           NSMouseInRect(view_point, _tutorTestMeButton.frame,
                                         _view.isFlipped);
  _panel.ignoresMouseEvents = !test_me_hit &&
                              !(_coachCardActive && contains(_coachPageRect)) &&
                              !std::ranges::any_of(_tutorDepthRects, contains);
}

- (BOOL)publishNotchInbox:(NSArray*)items count:(NSNumber*)count {
  if (!_browserPresented || _disposed) {
    return NO;
  }
  // Retain changes while the document is loading so commit can show the
  // latest inbox without waiting for the next publisher retry.
  [self updateNotchInbox:items count:count];
  // WebKit can commit before the Ask drawer subscribes. Keep the fallback
  // available until this document can receive the inbox and action results.
  return _committed && _panel.visible &&
         [_latest[@"orb://presentation"][@"docked"] boolValue] &&
         [_subscriptions.allValues containsObject:@"notch://inbox"] &&
         [_subscriptions.allValues containsObject:@"notch://report"];
}

- (void)show {
  if (!_browserPresented) {
    return;
  }
  if (_spec->kind == Kind::kNotify) {
    NSNumber* enabled = _latest[@"notifications-enabled-changed"] ?: @YES;
    if (!enabled.boolValue) {
      [self hide];
      return;
    }
  }
  if (_spec->kind == Kind::kOrb && ![self isComposerVoiceEar] &&
      _trayVoiceVisible == false && _notchCount.intValue == 0 &&
      !_notchRuns.count) {
    return;
  }
  _wantsVisible = YES;
  if (!_committed || _disposed) {
    return;
  }
  _panel.level = _spec->kind == Kind::kHud && _expanded ? NSNormalWindowLevel
                                                        : _spec->level;
  if (_spec->kind == Kind::kNotify) {
    (void)magican::helpers::HelperNotifications(_panel).SetVisible(true);
  } else if (_spec->kind == Kind::kHud || _spec->kind == Kind::kPicker) {
    [_panel makeKeyAndOrderFront:nil];
  } else {
    [_panel orderFrontRegardless];
  }
  [self setSurfaceState:@"visible"];
  [self updateAmbientVisibility];
  [self updateCoachHit];
}

- (BOOL)canDeliverNeedsYouNotification {
  return _spec->kind == Kind::kNotify && _browserPresented && _committed &&
         !_disposed && [_latest[@"notifications-enabled-changed"] boolValue];
}

- (void)hide {
  if (_spec->kind == Kind::kOrb &&
      ([self isComposerVoiceEar] || _trayVoiceVisible == true) &&
      _browserPresented && _committed && !_disposed) {
    return;
  }
  [self hideWithState:@"hidden"];
}

- (void)releaseTutorAudioFocus {
  if (!_tutorFocus) {
    return;
  }
  _tutorFocus = NO;
  if (_spec->kind != Kind::kDraw || !_emitEvent) {
    return;
  }
  NSString* owner = self.drawOwner;
  if (![owner isEqualToString:@"tutor"] && ![owner isEqualToString:@"stage"]) {
    return;
  }
  _emitEvent.Run({magican::helpers::Message::Kind::kEvent, 0,
                  "voice.tutor.focus",
                  base::DictValue()
                      .Set("lease", base::SysNSStringToUTF8(_lease))
                      .Set("owner", base::SysNSStringToUTF8(owner))
                      .Set("active", false)});
}

- (void)hideWithState:(NSString*)state {
  [self clearDockedCaption];
  [self closeNotchCompletion];
  _orbPressY.reset();
  _orbDragOriginY.reset();
  if (_orbActionsOpen) {
    _orbActionsOpen = NO;
    if (!_disposed) {
      [self presentOrb:@"resting"];
    }
  }
  [self releaseTutorAudioFocus];
  if (_spec->kind == Kind::kAssist) {
    [self retireAssistData];
    _assistCaptureTarget = nil;
    _assistCaptureId = nil;
    magican::helpers::NoteAssistMenuOpen(false);
    [self abortInsert];
    [self dismissAssistPresentation];
  }
  const bool was_visible = _wantsVisible;
  _wantsVisible = NO;
  if (_spec->kind == Kind::kDraw) {
    [self releaseDrawTextInput];
    [self clearTutorTestMeControl];
    [self setTutorDepthRects:nil];
  }
  if (_spec->kind == Kind::kHud) {
    _pendingScreenCapture = nil;
    auto& pending = magican::helpers::PendingScreenPresentation();
    if ((was_visible || _disposed || [state isEqualToString:@"failed"]) &&
        pending.hud_lease == base::SysNSStringToUTF8(_lease)) {
      pending = {};
    }
  } else if (_spec->kind == Kind::kPicker && !_pickerCaptureId.empty()) {
    const auto id = std::exchange(_pickerCaptureId, {});
    const auto lease = std::exchange(_pickerCaptureLease, {});
    magican::helpers::PendingScreenPresentation().Take(id, lease);
    if (std::exchange(_pickerLocalPreview, NO) && _emitEvent) {
      magican::helpers::EmitScreenCaptureFailure(_emitEvent, lease, id,
                                                 "screen_capture_cancelled");
    }
  }
  [self setBlackboard:NO];
  if (_spec->kind == Kind::kAssist) {
    [self stopTakingKeys];
  }
  if (_spec->kind == Kind::kNotify && _committed && !_disposed) {
    [self stopTakingKeys];
    (void)magican::helpers::HelperNotifications(_panel).SetVisible(false);
  } else {
    [_panel orderOut:nil];
  }
  [self setSurfaceState:state];
  [self updateAmbientVisibility];
}

- (void)updateAmbientVisibility {
  if (!_committed || _disposed ||
      !magican::helpers::IsSurfaceDocument(_view.URL, _document)) {
    return;
  }
  const bool visible = _browserPresented && _wantsVisible && _panel.visible &&
                       (_panel.occlusionState & NSWindowOcclusionStateVisible);
  if (_ambientVisible == visible) {
    return;
  }
  _ambientVisible = visible;
  [_view callAsyncJavaScript:
             @"window.__magicanDesktopSetAmbientVisibility(visible)"
                   arguments:@{@"visible" : @(visible)}
                     inFrame:nil
              inContentWorld:WKContentWorld.pageWorld
           completionHandler:nil];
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
  [_panel releaseKeyboardFocusKeepingVisible:_wantsVisible];
}

- (void)restartPicker {
  _selection.clear();
  [self sendEvent:@"screen-region-picker-reset" payload:NSNull.null];
}

- (void)armPickerCapture:(const std::string&)captureId
                   lease:(const std::string&)lease
            localPreview:(BOOL)localPreview {
  _pickerCaptureId = captureId;
  _pickerCaptureLease = lease;
  _pickerLocalPreview = localPreview;
  _pickerLocalRegion.reset();
  if (_pickerLocalCancellation) {
    _pickerLocalCancellation->data.Set();
    _pickerLocalCancellation.reset();
  }
}

- (BOOL)settleLocalPicker:(const std::string&)captureId
                    lease:(const std::string&)lease
                    allow:(BOOL)allow {
  auto& pending = magican::helpers::PendingScreenPresentation();
  if (_disposed || !pending.Matches(captureId, lease)) {
    return NO;
  }
  if (!allow) {
    pending.Take(captureId, lease);
    _pickerLocalRegion.reset();
    if (_pickerLocalCancellation) {
      _pickerLocalCancellation->data.Set();
      _pickerLocalCancellation.reset();
    }
    if (_pickerLocalPreview && _pickerCaptureId == captureId) {
      _pickerCaptureId.clear();
      _pickerCaptureLease.clear();
      _pickerLocalPreview = NO;
      [self hide];
    }
    return YES;
  }
  const auto region = std::exchange(_pickerLocalRegion, std::nullopt);
  if (!region) {
    return NO;
  }
  NSScreen* screen = FindScreen(DisplayId(_screen), false);
  if (!screen ||
      !CGRectEqualToRect(CGDisplayBounds(DisplayId(screen)),
                         _pickerLocalDisplayBounds) ||
      !NSEqualRects(screen.frame, _initialScreenFrame) ||
      screen.backingScaleFactor != _initialScreenScale ||
      !HasScreenRecordingGrant()) {
    pending.Take(captureId, lease);
    return NO;
  }
  _pickerLocalCancellation =
      base::MakeRefCounted<magican::helpers::LocalScreenCancellation>();
  magican::helpers::CaptureScreenForHud(screen, *region, lease, captureId,
                                        _emitEvent, _pickerLocalCancellation);
  return YES;
}

- (void)dispose {
  if (_pickerLocalCancellation) {
    _pickerLocalCancellation->data.Set();
    _pickerLocalCancellation.reset();
  }
  [self closeNotchCompletion];
  if (_notchRunsExpiry) {
    dispatch_source_cancel(_notchRunsExpiry);
    _notchRunsExpiry = nil;
  }
  _disposed = YES;
  [self stopCoachHitTimer];
  if (_orbMouseMonitor) {
    [NSEvent removeMonitor:_orbMouseMonitor];
    _orbMouseMonitor = nil;
  }
  if (_spec->kind == Kind::kNotify) {
    magican::helpers::ClearNotchPublisher();
  }
  [self abortInsert];
  [self finishCapture:base::DictValue().Set("capture_id", _captureId)];
  _browserPresented = NO;
  for (NSString* key in [_shellReplies.allKeys copy]) {
    [self finishShellCommand:key ok:NO];
  }
  for (NSString* key in [_notchReadReplies.allKeys copy]) {
    [self finishNotchRead:key result:nil];
  }
  for (NSString* key in [_catalogReplies.allKeys copy]) {
    id stored = _catalogReplies[key];
    [_catalogReplies removeObjectForKey:key];
    void (^reply)(id, NSString*) = stored;
    reply(nil, @"Desktop surface command unavailable");
  }
  for (NSString* key in [_configReplies.allKeys copy]) {
    id stored = _configReplies[key];
    [_configReplies removeObjectForKey:key];
    void (^reply)(id, NSString*) = stored;
    reply(nil, @"Desktop surface command unavailable");
  }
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
  // Either way the blackboard decides keyboard focus from here.
  _drawTextInput = NO;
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
  [self updateCoachHit];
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

- (void)windowDidChangeOcclusionState:(NSNotification*)notification {
  if (notification.object == _panel) {
    [self updateAmbientVisibility];
  }
}

- (void)windowDidResignKey:(NSNotification*)notification {
  if (_spec->kind == Kind::kAssist) {
    // An insert resigns key on purpose. Do not treat that as focus loss.
    if (_inserting) {
      return;
    }
    _panel.admitsKey = NO;
  }
  if (_spec->kind == Kind::kDraw && _drawTextInput && !_blackboard) {
    // A click elsewhere ends the loan. Another click on the field asks again.
    _drawTextInput = NO;
    _panel.admitsKey = NO;
  }
  if (_blackboard || (_spec->kind == Kind::kPicker && _pickerLocalPreview &&
                      !_pickerCaptureId.empty())) {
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
  [self clearDockedCaption];
  _ambientVisible.reset();
  if (_spec->kind == Kind::kDraw) {
    [self clearTutorTestMeControl];
  }
  [self releaseTutorAudioFocus];
  [self retireAssistData];
  [_subscriptions removeAllObjects];
  if (_spec->kind == Kind::kNotify) {
    magican::helpers::ClearNotchPublisher(/*retire_document=*/true);
    for (NSString* key in [_notchReadReplies.allKeys copy]) {
      [self finishNotchRead:key result:nil];
    }
  }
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
  [self updateAmbientVisibility];
}

- (void)failNavigation {
  _committed = NO;
  _browserPresented = NO;
  if (_spec->kind == Kind::kDraw) {
    [self clearTutorTestMeControl];
  }
  [self retireAssistData];
  if (_spec->kind == Kind::kNotify) {
    magican::helpers::ClearNotchPublisher(/*retire_document=*/true);
  }
  if (_spec->kind == Kind::kPicker && _emitEvent && !_pickerCaptureId.empty()) {
    magican::helpers::EmitScreenCaptureFailure(
        _emitEvent, std::exchange(_pickerCaptureLease, {}),
        std::exchange(_pickerCaptureId, {}), "screen_surface_unavailable");
  }
  [self finishCapture:base::DictValue().Set("capture_id", _captureId)];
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

- (void)helperThemeChanged:(NSNotification*)notification {
  [self acceptBrowserEvent:@"app-theme-changed" payload:notification.userInfo];
}

- (BOOL)acceptCoachStep:(const base::DictValue&)step {
  constexpr double kMaxCoachGeneration = 9007199254740991.0;
  const std::optional<double> sequence = step.FindDouble("sequence");
  if (!sequence || *sequence <= 0 || std::floor(*sequence) != *sequence ||
      *sequence > kMaxCoachGeneration ||
      *sequence <= _lastCoachSequence) {
    return NO;
  }
  _lastCoachSequence = static_cast<int64_t>(*sequence);
  if (step.FindBool("dismiss").value_or(false)) {
    _visibleCoachStep.clear();
    [_latest removeObjectForKey:@"overlay-coach-step"];
    [self sendEvent:@"overlay-coach-step" payload:NSNull.null];
    return YES;
  }
  const auto bounded_text = [](const std::string* value, size_t max_bytes) {
    return !value || (!value->empty() && value->size() <= max_bytes);
  };
  const std::string* lesson_id = step.FindString("lessonId");
  const std::string* step_id = step.FindString("stepId");
  const std::string* instruction = step.FindString("instruction");
  const std::optional<double> step_index = step.FindDouble("stepIndex");
  const std::optional<double> total_steps = step.FindDouble("totalSteps");
  const std::optional<double> generation = step.FindDouble("presentationGeneration");
  const std::string* revision = step.FindString("tabRevision");
  if (!lesson_id || lesson_id->empty() || lesson_id->size() > 128 ||
      !step_id || step_id->empty() || step_id->size() > 128 ||
      !instruction || instruction->empty() || instruction->size() > 1600 ||
      !bounded_text(step.FindString("title"), 512) ||
      !bounded_text(step.FindString("whySummary"), 1600) ||
      !revision || revision->size() > 128 ||
      !step_index || !total_steps || *step_index < 1 ||
      *total_steps < *step_index ||
      *total_steps > 1000 || !generation || *generation < 1 ||
      *generation > kMaxCoachGeneration || std::floor(*generation) != *generation) {
    return NO;
  }
  base::DictValue target;
  if (const auto* raw_target = step.FindDict("target")) {
    target.Set("visible", raw_target->FindBool("visible").value_or(false));
    if (const std::string* name = raw_target->FindString("accessibleName")) {
      if (name->size() > 512) {
        return NO;
      }
      target.Set("accessibleName", *name);
    }
    if (const auto* rect = raw_target->FindDict("rect")) {
      const std::optional<double> x = rect->FindDouble("x");
      const std::optional<double> y = rect->FindDouble("y");
      const std::optional<double> w = rect->FindDouble("width");
      const std::optional<double> h = rect->FindDouble("height");
      if (!x || !y || !w || !h || std::abs(*x) > 20000 || std::abs(*y) > 20000 ||
          *w < 0 || *w > 20000 || *h < 0 || *h > 20000) {
        return NO;
      }
      target.Set("rect", base::DictValue().Set("x", *x).Set("y", *y).Set("width", *w).Set("height", *h));
    }
  }
  base::DictValue clean =
      base::DictValue()
          .Set("sequence", static_cast<double>(_lastCoachSequence))
          .Set("lessonId", *lesson_id)
          .Set("stepId", *step_id)
          .Set("stepIndex", *step_index)
          .Set("totalSteps", *total_steps)
          .Set("instruction", *instruction)
          .Set("target", std::move(target))
          .Set("tabRevision", *revision)
          .Set("presentationGeneration", *generation);
  if (const std::string* title = step.FindString("title")) clean.Set("title", *title);
  if (const std::string* why = step.FindString("whySummary")) clean.Set("whySummary", *why);
  if (const std::string* stage = step.FindString("stageId")) {
    if (stage->size() > 128) {
      return NO;
    }
    clean.Set("stageId", *stage);
  }
  _visibleCoachStep = clean.Clone();
  return [self acceptBrowserEvent:@"overlay-coach-step"
                          payload:JSONValue(base::Value(std::move(clean)))];
}

- (BOOL)acceptBrowserEvent:(NSString*)event payload:(id)payload {
  if (!event || !payload || !AllowsEvent(_spec->kind, event)) {
    return NO;
  }
  if (_spec->kind == Kind::kOrb && [event isEqualToString:@"orb://caption"]) {
    NSDictionary* caption = base::apple::ObjCCast<NSDictionary>(payload);
    NSString* text = base::apple::ObjCCast<NSString>(caption[@"text"]);
    if ([caption[@"role"] isEqual:@"user"] &&
        [ReadBoolean(caption[@"final_caption"]) boolValue] &&
        text.length > 0 && text.length <= 8 * 1024 && [self showDockedCaption]) {
      NSMutableDictionary* compact = [caption mutableCopy];
      compact[@"dock_revision"] = @(_dockedCaptionGeneration);
      payload = compact;
    }
  } else if (_spec->kind == Kind::kOrb &&
             [event isEqualToString:@"orb://phase"]) {
    NSDictionary* phase = base::apple::ObjCCast<NSDictionary>(payload);
    id state = phase[@"state"];
    if (state && [@[ @"off", @"disarming", @"paused", @"heard" ]
                     containsObject:state]) {
      [self clearDockedCaption];
    }
  }
  // Tray visibility is a preference for the legacy orb. The Composer ear
  // takes its visibility from the browser's surface lease.
  if ([event isEqualToString:@"orb://presentation"] &&
      ![self isComposerVoiceEar] && _trayVoiceVisible) {
    NSMutableDictionary* presentation =
        [base::apple::ObjCCast<NSDictionary>(payload) mutableCopy];
    if (presentation) {
      presentation[@"voice_visible"] = @(*_trayVoiceVisible);
      payload = presentation;
      if (!*_trayVoiceVisible && _notchCount.intValue == 0 &&
          !_notchRuns.count && _wantsVisible) {
        [self hide];
      } else if (!*_trayVoiceVisible &&
                 (_notchCount.intValue > 0 || _notchRuns.count) &&
                 !_wantsVisible) {
        [self show];
      }
    }
  }
  if ([event isEqualToString:@"screen-ask-capture"]) {
    NSDictionary* capture = base::apple::ObjCCast<NSDictionary>(payload);
    if (!capture || !_browserPresented || !_wantsVisible || _disposed ||
        !base::apple::ObjCCast<NSString>(capture[@"capture_id"]).length ||
        !base::apple::ObjCCast<NSString>(capture[@"session_id"]).length) {
      return NO;
    }
    _pendingScreenCapture = capture;
    [self sendEvent:event payload:capture];
    return YES;
  }
  if ([event isEqualToString:@"notifications-enabled-changed"]) {
    NSNumber* enabled = ReadBoolean(payload);
    if (!enabled) {
      return NO;
    }
    _latest[event] = enabled;
    if (!enabled.boolValue) {
      if (_spec->kind == Kind::kNotify) {
        magican::helpers::UpdateNeedsYouNotification(false);
      }
      [self hide];
    }
    [self sendEvent:event payload:enabled];
    return YES;
  }
  if (_spec->kind == Kind::kAssist &&
      [event isEqualToString:@"contextual-assist-target"]) {
    NSDictionary* target = base::apple::ObjCCast<NSDictionary>(payload);
    _assistCaptureTarget = nil;
    _assistCaptureId = nil;
    if (target) {
      NSMutableDictionary* current = [target mutableCopy];
      _assistCaptureTarget = base::SysUTF8ToNSString(
          base::Uuid::GenerateRandomV4().AsLowercaseString());
      current[@"capture_target_id"] = _assistCaptureTarget;
      payload = current;
    }
  }
  // These stores have an initial getter. Retain the newest value across the
  // document's mount so events sent immediately after acquire are still seen.
  if ([event isEqualToString:@"contextual-assist-display"] ||
      [event isEqualToString:@"contextual-assist-target"] ||
      [event isEqualToString:@"orb://presentation"] ||
      [event isEqualToString:@"orb://phase"] ||
      [event isEqualToString:@"app-theme-changed"] ||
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
    if (pending.count < 512) {
      [pending addObject:payload];
    }
    return YES;
  }
  [self sendEvent:event payload:payload];
  return YES;
}

- (BOOL)drawBatch:(const base::DictValue&)batch {
  const auto* shapes = batch.FindList("shapes");
  const auto display = batch.FindDouble("display");
  if (!shapes || shapes->empty() || !display) {
    return NO;
  }
  NSScreen* screen = FindScreen(static_cast<CGDirectDisplayID>(*display), true);
  if (!screen) {
    return NO;
  }
  bool onlyClear = true;
  std::optional<bool> blackboard;
  for (const auto& item : *shapes) {
    const auto* entry = item.GetIfDict();
    const auto* shape = entry ? entry->FindDict("shape") : nullptr;
    if (!shape) {
      return NO;
    }
    const auto* type = shape->FindString("type");
    onlyClear &= type && *type == "clear";
    const auto* mode = shape->FindString("canvas_mode");
    if (!mode) {
      mode = shape->FindString("canvasMode");
    }
    if (mode && (*mode == "blackboard" || *mode == "screen_overlay")) {
      blackboard = *mode == "blackboard";
    }
  }
  if (_screen != screen) {
    [self setBlackboard:NO];
    _screen = screen;
    _initialScreenFrame = screen.frame;
    _initialScreenScale = screen.backingScaleFactor;
    [_panel setFrame:screen.frame display:YES];
  }
  if (!onlyClear) {
    _browserPresented = YES;
    [self show];
    if (blackboard) {
      [self setBlackboard:*blackboard];
    }
  }

  const auto generation = ++_drawGeneration;
  [_latest removeObjectForKey:@"draw-shapes"];
  __weak MagicanDesktopSurface* weakSelf = self;
  for (const auto& item : *shapes) {
    const auto& entry = item.GetDict();
    id shape = JSONValue(*entry.Find("shape"));
    const int delay = entry.FindInt("delay_ms").value_or(0);
    if (delay <= 0 || onlyClear) {
      [self acceptBrowserEvent:@"overlay-draw-shape" payload:shape];
      continue;
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, delay * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                     MagicanDesktopSurface* surface = weakSelf;
                     if (surface && !surface->_disposed &&
                         generation == surface->_drawGeneration) {
                       [surface acceptBrowserEvent:@"overlay-draw-shape"
                                           payload:shape];
                     }
                   });
  }
  if (onlyClear) {
    [self hide];
  }
  return YES;
}

- (void)placeAssist:(const base::DictValue&)body
       presentation:(NSString*)presentation {
  [self abortInsert];
  [self dismissAssistPresentation];
  _boundTarget = magican::helpers::InsertionTargetFromBody(body);
  _assistPresentation = [presentation copy];
  const auto x = body.FindDouble("anchorX");
  const auto y = body.FindDouble("anchorY");
  NSScreen* screen = NSScreen.screens.firstObject;
  NSPoint center = NSMakePoint(NSMidX(screen.frame), NSMidY(screen.frame));
  if (x && y) {
    for (NSScreen* candidate in NSScreen.screens) {
      const auto display = DisplayId(candidate);
      const CGRect bounds = CGDisplayBounds(display);
      const CGFloat scale = candidate.backingScaleFactor;
      const NSPoint point =
          NSMakePoint(*x / scale, NSMaxY(screen.frame) - *y / scale);
      if (CGRectContainsPoint(bounds, CGPointMake(*x / scale, *y / scale))) {
        screen = candidate;
        center = point;
        break;
      }
    }
  }
  _screen = screen;
  _anchor = center;
  _expanded = YES;
  magican::helpers::NoteAssistMenuOpen(true);
  const NSSize size = NSMakeSize(kAssistWindowWidth, 520);
  const NSPoint origin =
      NSMakePoint(center.x - size.width / 2, center.y - size.height / 2);
  [_panel resizeAssistToFrame:FitAt(screen.visibleFrame, origin, size)];
  _browserPresented = YES;
  [self show];
}

- (void)finishInsert:(BOOL)ok
              reason:(NSString*)reason
         returnFocus:(BOOL)returnFocus {
  if (!_inserting) {
    return;
  }
  _inserting = NO;
  ++_insertGeneration;
  if (returnFocus && !_disposed && _wantsVisible) {
    _panel.admitsKey = YES;
    [_panel makeKeyAndOrderFront:nil];
  }
  void (^reply)(id, NSString*) = _insertReply;
  _insertReply = nil;
  if (!reply) {
    return;
  }
  if (ok) {
    reply(@{@"ok" : @YES}, nil);
    return;
  }
  reply(@{@"ok" : @NO,
          @"reason" : reason ?: @"nothing was inserted"},
        nil);
}

- (void)abortInsert {
  [self finishInsert:NO
              reason:@"This Assist presentation ended."
         returnFocus:NO];
}

- (void)insertContextualText:(NSString*)text
                       reply:(void (^)(id, NSString*))reply {
  if (_inserting || _pasteTickets > 0 ||
      magican::helpers::PasteboardTicket::TransactionOutstanding()) {
    reply(@{@"ok" : @NO, @"reason" : @"an insert is already in progress"},
          nil);
    return;
  }
  if (_disposed || !_wantsVisible || !_boundTarget) {
    reply(@{@"ok" : @NO, @"reason" : @"no insertion target is bound"}, nil);
    return;
  }
  const std::string trimmed(base::TrimWhitespaceASCII(
      base::SysNSStringToUTF8(text), base::TRIM_ALL));
  if (trimmed.empty()) {
    reply(@{@"ok" : @NO, @"reason" : @"nothing to insert"}, nil);
    return;
  }
  if (trimmed.size() > 100000) {
    reply(@{@"ok" : @NO, @"reason" : @"text is too long"}, nil);
    return;
  }
  _inserting = YES;
  const NSUInteger generation = ++_insertGeneration;
  _insertReply = [reply copy];
  NSString* staged = base::SysUTF8ToNSString(trimmed);
  const magican::helpers::InsertionTarget bound = *_boundTarget;
  // Resign key before the delay so a focus-lost event sees the flag.
  [self stopTakingKeys];
  __weak MagicanDesktopSurface* weak = self;
  constexpr int64_t kFocusSettleNs = 90 * NSEC_PER_MSEC;
  constexpr int64_t kPasteSettleNs = 160 * NSEC_PER_MSEC;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, kFocusSettleNs),
                 dispatch_get_main_queue(), ^{
                   MagicanDesktopSurface* surface = weak;
                   if (!surface || surface->_disposed ||
                       surface->_insertGeneration != generation) {
                     return;
                   }
                   const std::string utf8 = base::SysNSStringToUTF8(staged);
                   const auto front = magican::helpers::ReadInsertionFocus();
                   const bool secure =
                       front && front->security_verified &&
                       magican::helpers::IsSecureTextRole(front->role,
                                                          front->subrole);
                   const bool matches =
                       front && magican::helpers::InsertionTargetMatches(
                                    *front, bound);
                   if (magican::helpers::DecidePaste(true, utf8, matches,
                                                     secure) !=
                       magican::helpers::PasteDecision::kStage) {
                     NSString* reason =
                         secure ? @"secure field — nothing was inserted"
                                : @"focus moved — nothing was inserted";
                     [surface finishInsert:NO reason:reason returnFocus:YES];
                     return;
                   }
                   auto ticket =
                       magican::helpers::PasteboardTicket::StageAndPaste(
                           utf8, bound);
                   if (!ticket) {
                     [surface finishInsert:NO
                                    reason:@"could not stage the paste"
                               returnFocus:YES];
                     return;
                   }
                   // The settle block owns the ticket. Hiding the surface
                   // must not restore the clipboard before this runs, and a
                   // new insert must not snapshot this staged draft.
                   surface->_pasteTickets += 1;
                   auto* held = new magican::helpers::PasteboardTicket(
                       std::move(*ticket));
                   dispatch_after(
                       dispatch_time(DISPATCH_TIME_NOW, kPasteSettleNs),
                       dispatch_get_main_queue(), ^{
                         std::unique_ptr<magican::helpers::PasteboardTicket>
                             owner(held);
                         owner->Restore();
                         MagicanDesktopSurface* later = weak;
                         if (later && later->_pasteTickets > 0) {
                           later->_pasteTickets -= 1;
                         }
                         if (!later || later->_disposed ||
                             later->_insertGeneration != generation) {
                           return;
                         }
                         [later finishInsert:NO
                                      reason:@"paste was staged; insertion "
                                             @"was not confirmed"
                                 returnFocus:NO];
                       });
                 });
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
    if (_emitEvent && !_pickerCaptureId.empty()) {
      magican::helpers::EmitScreenCaptureFailure(
          _emitEvent, std::exchange(_pickerCaptureLease, {}),
          std::exchange(_pickerCaptureId, {}), "display_unavailable");
    }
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
  if (_emitEvent && _browserPresented && !_pickerCaptureId.empty()) {
    const auto id = std::exchange(_pickerCaptureId, {});
    const auto lease = std::exchange(_pickerCaptureLease, {});
    const bool local_preview = std::exchange(_pickerLocalPreview, NO);
    const auto display = DisplayId(screen);
    const auto bounds = CGDisplayBounds(display);
    const CGRect source = CGRectIntersection(
        CGRectMake(0, 0, bounds.size.width, bounds.size.height),
        CGRectMake(x1 / vw.doubleValue * bounds.size.width,
                   y1 / vh.doubleValue * bounds.size.height,
                   (x2 - x1) / vw.doubleValue * bounds.size.width,
                   (y2 - y1) / vh.doubleValue * bounds.size.height));
    if (local_preview) {
      _pickerLocalRegion = source;
      _pickerLocalDisplayBounds = bounds;
    }
    __weak MagicanDesktopSurface* weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 140 * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
      MagicanDesktopSurface* surface = weakSelf;
      if (!surface || surface->_disposed ||
          !magican::helpers::PendingScreenPresentation().Matches(id, lease)) {
        return;
      }
      // A local selection carries no pixels. Only the browser's subsequent
      // approval authorizes the helper to read this region.
      if (local_preview) {
        surface->_emitEvent.Run(
            {magican::helpers::Message::Kind::kEvent, 0,
             "screen.capture.selected",
             base::DictValue().Set("capture_id", id).Set("lease", lease)});
        return;
      }
      if (CGRectEqualToRect(CGDisplayBounds(display), bounds) &&
          screen.backingScaleFactor == surface->_initialScreenScale) {
        magican::helpers::CaptureScreenForHud(screen, source, lease, id,
                                             surface->_emitEvent);
      } else {
        magican::helpers::EmitScreenCaptureFailure(
            surface->_emitEvent, lease, id, "display_unavailable");
      }
    });
  }
  [self hide];
  return NSNull.null;
}

- (id)invoke:(NSString*)command args:(NSDictionary*)args {
  Kind kind = _spec->kind;

  if ([command isEqualToString:@"get_app_theme"] && args.count == 0) {
    return HelperTheme() ?: @{@"name" : @"", @"tokens" : @{}};
  }
  if ([command isEqualToString:@"set_app_theme"]) {
    NSString* name = base::apple::ObjCCast<NSString>(args[@"name"]);
    NSDictionary* tokens = base::apple::ObjCCast<NSDictionary>(args[@"tokens"]);
    if (args.count != 2 || !name || name.length > 64 || !tokens ||
        tokens.count > 64) {
      return nil;
    }
    NSMutableDictionary<NSString*, NSString*>* bounded =
        [[NSMutableDictionary alloc] init];
    for (id key in tokens) {
      NSString* word = base::apple::ObjCCast<NSString>(key);
      NSString* value = base::apple::ObjCCast<NSString>(tokens[key]);
      if (!word || !value || ![word hasPrefix:@"--"] || word.length > 64 ||
          value.length > 512) {
        return nil;
      }
      bounded[word] = value;
    }
    NSString* carried =
        base::apple::ObjCCast<NSString>(HelperTheme()[@"motion"]);
    const bool keep_motion =
        carried && ([carried isEqualToString:@"full"] ||
                    [carried isEqualToString:@"calm"] ||
                    [carried isEqualToString:@"still"]);
    NSDictionary* updated =
        keep_motion ? @{
          @"name" : name,
          @"tokens" : [bounded copy],
          @"motion" : carried,
        }
                    : @{@"name" : name, @"tokens" : [bounded copy]};
    if (![updated isEqual:HelperTheme()]) {
      HelperTheme() = updated;
      [NSNotificationCenter.defaultCenter
          postNotificationName:kThemeNotification
                        object:nil
                      userInfo:updated];
    }
    return NSNull.null;
  }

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
        !AllowsEvent(kind, event)) {
      return nil;
    }
    _subscriptions[handler] = event;
    if ([event isEqualToString:@"app-theme-changed"] ||
        [event isEqualToString:@"orb://composer"]) {
      id retained = _latest[event];
      if (retained) {
        [self sendEvent:event payload:retained];
      }
    }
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
        [command isEqualToString:@"plugin:window|start_dragging"]) {
      return [self beginOrbDrag] ? NSNull.null : nil;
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
      if ([command isEqualToString:@"get_hud_capture_available"]) {
        return @(_captureEnabled);
      }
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
        NSNumber* expanded = ReadBoolean(args[@"expanded"]);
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
        NSString* requested = base::apple::ObjCCast<NSString>(args[@"captureId"]);
        if (args.count != (requested ? 1u : 0u) || !_browserPresented ||
            !_wantsVisible) {
          return nil;
        }
        if (!_pendingScreenCapture ||
            (requested &&
             ![requested isEqual:_pendingScreenCapture[@"capture_id"]])) {
          return NSNull.null;
        }
        NSDictionary* capture = _pendingScreenCapture;
        _pendingScreenCapture = nil;
        return capture;
      }
      break;
    case Kind::kDraw:
      if ([command isEqualToString:@"set_tutor_test_me_control"]) {
        return [self setTutorTestMeControl:args] ? NSNull.null : nil;
      }
      if ([command isEqualToString:@"set_coach_card_rect"]) {
        [self setCoachCardRect:args];
        return NSNull.null;
      }
      if ([command isEqualToString:@"set_draw_text_input"]) {
        NSNumber* editing = ReadBoolean(args[@"editing"]);
        if (!editing || args.count != 1) {
          return nil;
        }
        [self setDrawTextInput:editing.boolValue];
        return NSNull.null;
      }
      if ([command isEqualToString:@"set_tutor_depth_rects"]) {
        NSString* owner = self.drawOwner;
        NSArray* rects = base::apple::ObjCCast<NSArray>(args[@"rects"]);
        if (!rects || args.count != 1 ||
            (![owner isEqualToString:@"tutor"] &&
             ![owner isEqualToString:@"stage"])) {
          return nil;
        }
        [self setTutorDepthRects:rects];
        return NSNull.null;
      }
      if ([command isEqualToString:@"tutor_coach_skip_step"] ||
          [command isEqualToString:@"tutor_coach_stop_lesson"] ||
          [command isEqualToString:@"tutor_coach_notify_show_me"]) {
        NSString* owner = self.drawOwner;
        NSDictionary* request =
            base::apple::ObjCCast<NSDictionary>(args[@"request"]);
        NSString* lesson_id =
            request ? base::apple::ObjCCast<NSString>(request[@"lessonId"])
                    : nil;
        NSString* tab_revision = request && request[@"tabRevision"] != NSNull.null
                                     ? base::apple::ObjCCast<NSString>(request[@"tabRevision"])
                                     : nil;
        NSNumber* generation =
            request ? FiniteNumber(request[@"presentationGeneration"]) : nil;
        constexpr double kMaxCoachGeneration = 9007199254740991.0;
        const BOOL stop = [command isEqualToString:@"tutor_coach_stop_lesson"];
        if (![owner isEqualToString:@"tutor"] &&
            ![owner isEqualToString:@"stage"]) {
          return @{@"ok" : @NO, @"error" : @"Draw owner is not active."};
        }
        if (!_emitEvent || _disposed || !_committed || !_browserPresented ||
            !_panel.visible || args.count != 1 || !request ||
            !lesson_id.length || lesson_id.length > 128 ||
            !tab_revision.length || tab_revision.length > 128 || !generation ||
            !std::isfinite(generation.doubleValue) ||
            generation.doubleValue < 1 ||
            generation.doubleValue > kMaxCoachGeneration ||
            std::floor(generation.doubleValue) != generation.doubleValue) {
          return @{@"ok" : @NO, @"error" : @"Coach action is not admitted."};
        }
        base::DictValue fields =
            base::DictValue()
                .Set("lease", base::SysNSStringToUTF8(_lease))
                .Set("owner", base::SysNSStringToUTF8(owner))
                .Set("command", base::SysNSStringToUTF8(command))
                .Set("lesson_id", base::SysNSStringToUTF8(lesson_id))
                .Set("tab_revision", base::SysNSStringToUTF8(tab_revision))
                .Set("presentation_generation", generation.doubleValue);
        // Native admission requires the visible card's exact current step;
        // the page performs the scoped engine write with its own credential.
        if (!stop) {
          NSString* step_id = base::apple::ObjCCast<NSString>(request[@"stepId"]);
          if (!step_id.length || step_id.length > 128) {
            return @{@"ok" : @NO, @"error" : @"Coach step is required."};
          }
          fields.Set("step_id", base::SysNSStringToUTF8(step_id));
        } else {
          NSString* stage_id = base::apple::ObjCCast<NSString>(request[@"stageId"]);
          if (!stage_id.length || stage_id.length > 128) {
            return @{@"ok" : @NO, @"error" : @"Coach stage is required."};
          }
          fields.Set("stage_id", base::SysNSStringToUTF8(stage_id));
        }
        if (!_coachCardActive || _visibleCoachStep.empty() ||
            !magican::helpers::CoachActionAdmitsCurrentStep(_visibleCoachStep,
                                                            fields)) {
          return @{@"ok" : @NO,
                   @"error" : @"Coach action is not for the visible current step."};
        }
        _emitEvent.Run({magican::helpers::Message::Kind::kEvent, 0,
                        "tutor.coach.action", std::move(fields)});
        return @{@"ok" : @YES, @"nativeAdmitted" : @YES};
      }
      if ([command isEqualToString:@"set_tutor_audio_focus"]) {
        NSNumber* active = ReadBoolean(args[@"active"]);
        NSString* owner = self.drawOwner;
        if (!active || args.count != 1 || _disposed || !_committed ||
            !_browserPresented || !_panel.visible ||
            (![owner isEqualToString:@"tutor"] &&
             ![owner isEqualToString:@"stage"])) {
          return nil;
        }
        if (_tutorFocus == active.boolValue) {
          return NSNull.null;
        }
        if (!_emitEvent) {
          return nil;
        }
        _tutorFocus = active.boolValue;
        _emitEvent.Run(
            {magican::helpers::Message::Kind::kEvent, 0, "voice.tutor.focus",
             base::DictValue()
                 .Set("lease", base::SysNSStringToUTF8(_lease))
                 .Set("owner", base::SysNSStringToUTF8(owner))
                 .Set("active", static_cast<bool>(active.boolValue))});
        return NSNull.null;
      }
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
        NSNumber* expanded = ReadBoolean(args[@"expanded"]);
        if (!expanded) {
          return nil;
        }
        _expanded = expanded.boolValue;
        magican::helpers::NoteAssistMenuOpen(_expanded);
        [_panel resizeAssistToFrame:FrameFor(*_spec, _screen, _expanded,
                                             _notifyHeight, _anchor)];
        return NSNull.null;
      }
      if ([command isEqualToString:@"set_contextual_assist_text_input"]) {
        NSNumber* editing = ReadBoolean(args[@"editing"]);
        if (!editing) {
          return nil;
        }
        if (!editing.boolValue) {
          [self stopTakingKeys];
        } else if (_browserPresented && _wantsVisible && _expanded &&
                   _panel.visible) {
          // The bridge requests keyboard focus only after a click on an
          // editable field. The panel keeps its nonactivating style.
          _panel.admitsKey = YES;
          [_panel makeKeyWindow];
        }
        return NSNull.null;
      }
      break;
    case Kind::kNotify:
      if ([command isEqualToString:@"drain_notch_answers"] && args.count == 0 &&
          _browserPresented) {
        return magican::helpers::DrainNotchAnswers();
      }
      if ([command isEqualToString:@"queue_notch_overlay_answer"]) {
        return _browserPresented && _committed && !_disposed &&
                       _panel.visible &&
                       magican::helpers::QueueNotchAnswer(args)
                   ? NSNull.null
                   : nil;
      }
      if ([command isEqualToString:@"publish_notch_inbox"]) {
        return _browserPresented &&
                       magican::helpers::PublishNotchSummary(command, args)
                   ? @{
                       @"systemArrival" :
                               magican::helpers::CurrentNeedsYouArrival()
                           ?: NSNull.null
                     }
                   : nil;
      }
      if ([command isEqualToString:@"publish_notch_runs"] ||
          [command isEqualToString:@"notch_report"]) {
        return _browserPresented &&
                       magican::helpers::PublishNotchSummary(command, args)
                   ? NSNull.null
                   : nil;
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
        NSNumber* focusable = ReadBoolean(args[@"focusable"]);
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
      if ([command isEqualToString:@"get_notch_inbox"] && args.count == 0) {
        return magican::helpers::GetNotchInbox();
      }
      if ([command isEqualToString:@"notch_answer"]) {
        if (!_browserPresented || !_panel.visible ||
            !magican::helpers::QueueNotchAnswer(args)) {
          return nil;
        }
        // Queue acceptance is not the answer result. Keep Needs-you visible
        // until the run's settled status snapshot confirms the wait ended.
        return NSNull.null;
      }
      if ([command isEqualToString:@"notch_set_run_label"]) {
        NSNumber* open = args.count == 1 ? ReadBoolean(args[@"open"]) : nil;
        if (!open) {
          return nil;
        }
        _runLabelOpen = open.boolValue && !_inboxOpen && !_runsOpen &&
                        !_orbActionsOpen && _notchRuns.count != 0;
        [self presentOrb:_latest[@"orb://presentation"][@"mode"] ?: @"resting"];
        return NSNull.null;
      }
      if ([command isEqualToString:@"notch_set_inbox_height"]) {
        NSNumber* height =
            args.count == 1 ? FiniteNumber(args[@"height"]) : nil;
        if (!height) {
          return nil;
        }
        const double next = std::clamp(height.doubleValue, kOrbInboxMinHeight,
                                       kOrbInboxMaxHeight);
        const bool changed = std::abs(_inboxHeight - next) > 0.5;
        _inboxHeight = next;
        if (changed && _inboxOpen) {
          [self
              presentOrb:_latest[@"orb://presentation"][@"mode"] ?: @"resting"];
        }
        return NSNull.null;
      }
      if ([command isEqualToString:@"get_orb_intro"]) {
        return @{@"visible" : @NO, @"hints" : @[]};
      }
      if ([command isEqualToString:@"orb_set_reduced_motion"]) {
        NSNumber* reduced = ReadBoolean(args[@"reduced"]);
        NSString* completion_motion =
            base::apple::ObjCCast<NSString>(args[@"completion_motion"]);
        if (!reduced ||
            (args[@"completion_motion"] &&
             (!completion_motion ||
              ![@[@"full", @"calm", @"still"]
                  containsObject:completion_motion]))) {
          return nil;
        }
        const bool was_still = [self notchCompletionUsesStill];
        _reducedMotion = reduced.boolValue;
        _notchCompletionMotion = [completion_motion copy];
        if (!was_still && [self notchCompletionUsesStill]) {
          [self closeNotchCompletion];
        } else if ([_notchCompletionMotion isEqualToString:@"calm"] &&
                   _notchCompletionAnimation) {
          if (_notchCompletionAnimation.isAnimating) {
            [_notchCompletionAnimation finishImmediately];
          }
          _notchCompletionAnimation = nil;
        }
        return NSNull.null;
      }
      if ([command isEqualToString:@"composer_toggle_voice"]) {
        if (!_composerEnabled || !_emitEvent || !_browserPresented ||
            !_committed || _disposed || !_panel.visible || _attentionOnly ||
            args.count != 0) {
          return nil;
        }
        auto payload =
            base::DictValue().Set("lease", base::SysNSStringToUTF8(_lease));
        [self addOrbComposerAnchor:payload];
        YieldToBrowser();
        _emitEvent.Run({magican::helpers::Message::Kind::kEvent, 0,
                        "desktop.composer.open", std::move(payload)});
        return NSNull.null;
      }
      if ([command isEqualToString:@"orb_set_actions_open"]) {
        NSNumber* open = args.count == 1 ? ReadBoolean(args[@"open"]) : nil;
        if (!open || !_browserPresented || !_committed || _disposed ||
            !_panel.visible || _attentionOnly ||
            ![_latest[@"orb://presentation"][@"mode"]
                isEqualToString:@"resting"]) {
          return nil;
        }
        _orbActionsOpen = open.boolValue;
        if (_orbActionsOpen) {
          _inboxOpen = _runsOpen = _runLabelOpen = NO;
        }
        [self presentOrb:@"resting"];
        return NSNull.null;
      }
      if ([command isEqualToString:@"notch_show_runs"] ||
          [command isEqualToString:@"notch_set_inbox_open"]) {
        _orbActionsOpen = _runLabelOpen = NO;
        if ([command isEqualToString:@"notch_show_runs"]) {
          _runsOpen = _notchRuns.count > 0;
          _inboxOpen = NO;
          [self retireNotchNeedsYouForRunsOpen];
        } else {
          NSNumber* open = ReadBoolean(args[@"open"]);
          if (!open) {
            return nil;
          }
          _inboxOpen = open.boolValue;
          _runsOpen = NO;
        }
        [self presentOrb:@"resting"];
        return NSNull.null;
      }
      if ([command isEqualToString:@"orb_spotlight"] ||
          [command isEqualToString:@"orb_collapse"]) {
        _inboxOpen = _runsOpen = _orbActionsOpen = _runLabelOpen = NO;
        const BOOL spotlight = [command isEqualToString:@"orb_spotlight"];
        // Stay on the ear's display. A panel must not carry the ear to the
        // display under the pointer.
        [self presentOrb:spotlight ? @"spotlight" : @"resting"];
        return NSNull.null;
      }
      if (args.count == 0 && [@[
            @"orb_cancel_conversation", @"orb_start_conversation",
            @"orb_disarm", @"orb_rearm", @"orb_pause_one_hour", @"orb_resume",
            @"end_live_ptt", @"toggle_live_ptt_mute", @"interrupt_live_ptt",
            @"toggle_voice_output_mute"
          ] containsObject:command]) {
        return [self sendOrbControl:command] ? NSNull.null : nil;
      }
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
        if (!_latest[@"orb://phase"]) {
          [self applyOrbAction:base::DictValue().Set("action", "snapshot")];
        }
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

- (void)dismissAssistPresentation {
  if (_emitEvent && _assistPresentation) {
    _emitEvent.Run({magican::helpers::Message::Kind::kEvent, 0,
                    magican::helpers::kAssistDismiss,
                    base::DictValue()
                        .Set("lease", base::SysNSStringToUTF8(_lease))
                        .Set("presentation",
                             base::SysNSStringToUTF8(_assistPresentation))});
  }
  _assistPresentation = nil;
  _assistRequest = nil;
  auto reply = _assistReply;
  _assistReply = nil;
  if (reply) {
    reply(nil, @"This Assist presentation ended.");
  }
}

- (void)generateAssist:(NSDictionary*)args
                 reply:(void (^)(id, NSString*))reply {
  if (!_emitEvent || !_assistPresentation || !_expanded || !_panel.visible ||
      !_wantsVisible || !_browserPresented || _assistReply) {
    reply(nil, @"Reopen Assist on the source page.");
    return;
  }
  NSDictionary* request = base::apple::ObjCCast<NSDictionary>(args[@"request"]);
  NSString* action = base::apple::ObjCCast<NSString>(request[@"actionId"]);
  NSString* personality =
      base::apple::ObjCCast<NSString>(request[@"personality"]);
  NSString* prompt = base::apple::ObjCCast<NSString>(request[@"userPrompt"]);
  NSString* requested_presentation =
      base::apple::ObjCCast<NSString>(request[@"presentationId"]);
  std::string requested_id;
  if (requested_presentation) {
    requested_id = base::SysNSStringToUTF8(requested_presentation);
  }
  // Compare the id the page captured before its await. Do not stamp a newer
  // surface presentation onto a late request.
  const auto presentation = magican::helpers::PresentationToDispatch(
      base::SysNSStringToUTF8(_assistPresentation), requested_id);
  if (!presentation) {
    reply(nil, @"This Assist presentation ended.");
    return;
  }
  const auto id = base::Uuid::GenerateRandomV4().AsLowercaseString();
  const bool composer = [action isEqualToString:@"open_hud"];
  auto event = magican::helpers::MakeAssistGenerateEvent(
      "invoke_contextual_assist_action", base::SysNSStringToUTF8(_lease),
      *presentation, id, base::SysNSStringToUTF8(action),
      composer ? std::string() : base::SysNSStringToUTF8(personality),
      composer ? std::string() : base::SysNSStringToUTF8(prompt));
  if (!event) {
    reply(nil, @"Invalid Assist action.");
    return;
  }

  // Return any keyboard focus borrowed for editing before requesting pixels.
  [self stopTakingKeys];
  _assistRequest = base::SysUTF8ToNSString(id);
  _assistReply = [reply copy];
  _emitEvent.Run(std::move(*event));
  __weak MagicanDesktopSurface* weak = self;
  NSString* pending = _assistRequest;
  dispatch_after(
      dispatch_time(DISPATCH_TIME_NOW, 225 * NSEC_PER_SEC),
      dispatch_get_main_queue(), ^{
        MagicanDesktopSurface* surface = weak;
        if (surface && [surface->_assistRequest isEqualToString:pending]) {
          [surface dismissAssistPresentation];
        }
      });
}

- (BOOL)finishAssist:(const base::DictValue&)payload {
  const auto* presentation = payload.FindString("presentation");
  const auto* request_id = payload.FindString("id");
  if (!_assistReply || !presentation || !request_id ||
      ![_assistPresentation
          isEqualToString:base::SysUTF8ToNSString(*presentation)] ||
      ![_assistRequest isEqualToString:base::SysUTF8ToNSString(*request_id)]) {
    return NO;
  }
  auto reply = _assistReply;
  _assistReply = nil;
  _assistRequest = nil;
  const auto* result = payload.FindDict("result");
  if (const auto* target =
          result ? result->FindDict("retry_target") : nullptr) {
    auto current = target->Clone();
    current.Set("presentation_id", *presentation);
    [self acceptBrowserEvent:@"contextual-assist-target"
                     payload:JSONValue(base::Value(std::move(current)))];
  }
  id value = result ? JSONValue(*result) : nil;
  reply(value, value ? nil : @"Assist could not generate from this page.");
  return value != nil;
}

- (BOOL)forwardShellCommand:(NSString*)command
                       args:(NSDictionary*)args
                      reply:(void (^)(id, NSString*))reply {
  const bool notchOpen = _spec->kind == Kind::kNotify &&
                         [command isEqualToString:@"notch_open_answer"];
  const bool runsOpen =
      _spec->kind == Kind::kOrb && [command isEqualToString:@"notch_open_run"];
  const bool inboxOpen = _spec->kind == Kind::kOrb &&
                         [command isEqualToString:@"notch_open_attention"];
  const bool assistTool =
      _spec->kind == Kind::kOrb && [command isEqualToString:@"orb_open_assist"];
  const bool quickAutomate =
      _spec->kind == Kind::kOrb &&
      [command isEqualToString:@"orb_open_quick_automate"];
  const bool open = notchOpen || runsOpen || inboxOpen || assistTool ||
                    quickAutomate ||
                    (_spec->kind == Kind::kOrb &&
                     [command isEqualToString:@"orb_open_app"]) ||
                    (_spec->kind == Kind::kNotify &&
                     [command isEqualToString:@"open_app_at"]);
  const bool count = _spec->kind == Kind::kNotify &&
                     [command isEqualToString:@"set_pending_approval_count"];
  if (!open && !count) {
    return NO;
  }
  if (!_emitEvent || _shellReplies.count >= 8) {
    reply(nil, @"Browser shell is unavailable");
    return YES;
  }
  auto payload = base::DictValue()
                     .Set("label", base::SysNSStringToUTF8(_spec->label))
                     .Set("lease", base::SysNSStringToUTF8(_lease));
  NSString* notchItem =
      notchOpen ? base::apple::ObjCCast<NSString>(args[@"id"]) : nil;
  NSString* notchAttempt =
      notchOpen ? base::apple::ObjCCast<NSString>(args[@"attempt"]) : nil;
  if (assistTool || quickAutomate) {
    if (!_browserPresented || !_committed || _disposed || !_panel.visible ||
        _attentionOnly || args.count != 0 ||
        !(_orbActionsOpen || (quickAutomate && _runsOpen))) {
      reply(nil, @"Orb tool refused");
      return YES;
    }
    payload.Set("verb", "open_orb_tool");
    payload.Set("tool", assistTool ? "assist" : "quick_automate");
    if (quickAutomate) {
      YieldToBrowser();
    }
  } else if (runsOpen) {
    // An empty selection opens the full list, including the overflow row.
    NSString* item =
        args.count == 0 ? @"" : base::apple::ObjCCast<NSString>(args[@"id"]);
    BOOL listed = args.count == 0;
    if (args.count == 1 && item.length > 0) {
      for (NSDictionary* run in _notchRuns) {
        if ([run[@"id"] isEqualToString:item]) {
          listed = YES;
          break;
        }
      }
    }
    if (!_panel.visible || !_committed || _disposed || !listed) {
      reply(nil, @"Live work selection refused");
      return YES;
    }
    payload.Set("verb", "open_live_work");
    payload.Set("item", [item isEqualToString:@"overflow"]
                            ? std::string()
                            : base::SysNSStringToUTF8(item));
    YieldToBrowser();
  } else if (open) {
    NSString* path = nil;
    if (notchOpen && _browserPresented && args.count == 2) {
      auto target =
          notchItem && notchAttempt
              ? magican::helpers::CommitNotchOpen(
                    notchItem, notchAttempt,
                    [self canDeliverNeedsYouNotification])
              : std::nullopt;
      if (target) {
        path = base::SysUTF8ToNSString(
            "/attention?attention_item=" +
            base::EscapeQueryParamValue(*target, /*use_plus=*/false));
      }
    } else if (inboxOpen && _panel.visible && args.count == 0) {
      path = @"/attention";
    } else if (!notchOpen && !inboxOpen && _panel.visible &&
               args.count == (_spec->kind == Kind::kOrb ? 0u : 1u)) {
      path = _spec->kind == Kind::kOrb
                 ? @"/home"
                 : base::apple::ObjCCast<NSString>(args[@"path"]);
    }
    if (!path || path.length > 2048) {
      reply(nil, @"Browser path refused");
      return YES;
    }
    payload.Set("verb", "open");
    payload.Set("path", base::SysNSStringToUTF8(path));
    YieldToBrowser();
  } else {
    NSNumber* value = FiniteNumber(args[@"count"]);
    if (args.count != 1 || !value || value.doubleValue != value.intValue ||
        value.intValue < 0) {
      reply(nil, @"Invalid approval count");
      return YES;
    }
    payload.Set("verb", "count");
    payload.Set("count", value.intValue);
  }
  const std::string request_id =
      base::Uuid::GenerateRandomV4().AsLowercaseString();
  NSString* key = base::SysUTF8ToNSString(request_id);
  if (runsOpen) {
    const double clicked_at = NotchRunNowMs();
    const uint64_t owner_revision = _notchRunsOwnerRevision;
    __weak MagicanDesktopSurface* weak = self;
    _shellReplies[key] = [^(id result, NSString* error) {
      MagicanDesktopSurface* surface = weak;
      if (surface && !error &&
          surface->_notchRunsOwnerRevision == owner_revision) {
        surface->_notchRunsViewedAt =
            std::max(surface->_notchRunsViewedAt, clicked_at);
        [surface updateNotchRuns:surface->_notchRuns];
        [surface publishNotchCompletionBadge:NO];
      }
      reply(result, error);
    } copy];
  } else {
    _shellReplies[key] = [reply copy];
  }
  payload.Set("id", request_id);
  _emitEvent.Run({magican::helpers::Message::Kind::kEvent, 0,
                  "desktop.shell.request", std::move(payload)});
  __weak MagicanDesktopSurface* weak = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 4 * NSEC_PER_SEC),
                 dispatch_get_main_queue(), ^{
                   MagicanDesktopSurface* surface = weak;
                   if (surface && surface->_shellReplies[key] && notchItem &&
                       notchAttempt) {
                     // The browser may already have opened the tab. Retire the
                     // attempt as unconfirmed before releasing the JS reply.
                     magican::helpers::ExpireNotchAnswer(notchItem,
                                                         notchAttempt);
                   }
                   [surface finishShellCommand:key ok:NO];
                 });
  return YES;
}

- (void)finishShellCommand:(NSString*)request ok:(BOOL)ok {
  id stored = _shellReplies[request];
  if (!stored) {
    return;
  }
  void (^reply)(id, NSString*) = stored;
  [_shellReplies removeObjectForKey:request];
  if (ok && _spec->kind == Kind::kOrb) {
    [self presentOrb:@"resting"];
  }
  reply(ok ? NSNull.null : nil, ok ? nil : @"Browser shell refused the action");
}

- (void)requestNotchRead:(NSDictionary*)args
                   reply:(void (^)(id, NSString*))reply {
  NSString* path = base::apple::ObjCCast<NSString>(args[@"path"]);
  if (!_browserPresented || !_emitEvent || _notchReadReplies.count >= 3 ||
      args.count != 1 || !path || path.length > 4096) {
    reply(nil, @"Notch feed unavailable.");
    return;
  }
  const auto id = base::Uuid::GenerateRandomV4().AsLowercaseString();
  NSString* key = base::SysUTF8ToNSString(id);
  _notchReadReplies[key] = [reply copy];
  _notchReadBodies[key] = [[NSMutableData alloc] init];
  _emitEvent.Run({magican::helpers::Message::Kind::kEvent, 0,
                  "desktop.notch.read",
                  base::DictValue()
                      .Set("id", id)
                      .Set("lease", base::SysNSStringToUTF8(_lease))
                      .Set("path", base::SysNSStringToUTF8(path))});
  __weak MagicanDesktopSurface* weak = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 18 * NSEC_PER_SEC),
                 dispatch_get_main_queue(), ^{
                   [weak finishNotchRead:key result:nil];
                 });
}

- (void)acceptNotchReadPart:(const base::DictValue&)part {
  const auto* id = part.FindString("id");
  NSString* key = id ? base::SysUTF8ToNSString(*id) : nil;
  NSMutableData* body = key ? _notchReadBodies[key] : nil;
  if (!body) {
    return;
  }
  const auto offset = part.FindInt("offset");
  const auto status = part.FindInt("status");
  const auto last = part.FindBool("last");
  const auto* encoded = part.FindString("base64");
  std::string decoded;
  if (!offset || *offset < 0 || static_cast<size_t>(*offset) != body.length ||
      !status || *status < 200 || *status > 599 || !last || !encoded ||
      (!encoded->empty() && !base::Base64Decode(*encoded, &decoded)) ||
      decoded.size() > magican::helpers::kNotchReadChunkBytes ||
      decoded.size() >
          magican::helpers::kNotchReadResponseBytes - body.length) {
    [self finishNotchRead:key result:nil];
    return;
  }
  [body appendBytes:decoded.data() length:decoded.size()];
  if (*last) {
    NSString* text = [[NSString alloc] initWithData:body
                                           encoding:NSUTF8StringEncoding];
    [self
        finishNotchRead:key
                 result:text ? @{@"status" : @(*status), @"body" : text} : nil];
  }
}

- (void)finishNotchRead:(NSString*)key result:(NSDictionary*)result {
  id stored = _notchReadReplies[key];
  if (!stored) {
    return;
  }
  [_notchReadReplies removeObjectForKey:key];
  [_notchReadBodies removeObjectForKey:key];
  void (^reply)(id, NSString*) = stored;
  reply(result, result ? nil : @"Notch feed unavailable.");
}

- (NSString*)holdAssistReply:(NSMutableDictionary<NSString*, id>*)replies
                       reply:(void (^)(id, NSString*))reply
                       event:(const char*)event
                     payload:(base::DictValue)payload {
  if (!_emitEvent || replies.count >= 8) {
    return nil;
  }
  const std::string id = base::Uuid::GenerateRandomV4().AsLowercaseString();
  NSString* key = base::SysUTF8ToNSString(id);
  payload.Set("id", id);
  payload.Set("label", base::SysNSStringToUTF8(_spec->label));
  payload.Set("lease", base::SysNSStringToUTF8(_lease));
  magican::helpers::Message message{
      magican::helpers::Message::Kind::kEvent, 0, event, std::move(payload)};
  if (!magican::helpers::Encode(message)) {
    return nil;
  }
  replies[key] = [reply copy];
  _emitEvent.Run(std::move(message));
  return key;
}

- (void)replyLocalCatalog:(void (^)(id, NSString*))reply {
  id local =
      JSONValue(base::Value(magican::helpers::LocalAssistCatalog()));
  if ([local isKindOfClass:NSArray.class]) {
    reply(local, nil);
    return;
  }
  reply(nil, @"Desktop surface command unavailable");
}

- (void)requestAssistCatalog:(void (^)(id, NSString*))reply {
  NSString* key = [self holdAssistReply:_catalogReplies
                                  reply:reply
                                  event:magican::helpers::kAssistCatalogEvent
                                payload:base::DictValue()];
  if (!key) {
    [self replyLocalCatalog:reply];
    return;
  }
  __weak MagicanDesktopSurface* weak = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 4 * NSEC_PER_SEC),
                 dispatch_get_main_queue(), ^{
                   [weak finishAssistCatalog:key states:nil];
                 });
}

- (void)requestAssistConfig:(void (^)(id, NSString*))reply {
  NSString* key = [self holdAssistReply:_configReplies
                                  reply:reply
                                  event:magican::helpers::kAssistConfigEvent
                                payload:base::DictValue()];
  if (!key) {
    reply(nil, @"Desktop surface command unavailable");
    return;
  }
  __weak MagicanDesktopSurface* weak = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 4 * NSEC_PER_SEC),
                 dispatch_get_main_queue(), ^{
                   [weak finishAssistConfig:key ok:NO config:nil];
                 });
}

- (void)finishAssistCatalog:(NSString*)request states:(id)states {
  id stored = _catalogReplies[request];
  if (!stored) {
    return;
  }
  void (^reply)(id, NSString*) = stored;
  [_catalogReplies removeObjectForKey:request];
  if ([states isKindOfClass:NSArray.class]) {
    reply(states, nil);
    return;
  }
  [self replyLocalCatalog:reply];
}

- (void)finishAssistConfig:(NSString*)request ok:(BOOL)ok config:(id)config {
  id stored = _configReplies[request];
  if (!stored) {
    return;
  }
  void (^reply)(id, NSString*) = stored;
  [_configReplies removeObjectForKey:request];
  if (ok && [config isKindOfClass:NSDictionary.class]) {
    reply(config, nil);
    return;
  }
  reply(nil, @"Desktop surface command unavailable");
}

- (void)requestAssistData:(base::DictValue)payload
                    reply:(void (^)(id, NSString*))reply {
  NSString* key = [self holdAssistReply:_assistDataReplies
                                  reply:reply
                                  event:magican::helpers::kAssistDataEvent
                                payload:std::move(payload)];
  if (!key) {
    reply(nil, @"Assist browser connection unavailable.");
    return;
  }
  __weak MagicanDesktopSurface* weak = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 8 * NSEC_PER_SEC),
                 dispatch_get_main_queue(), ^{
                   [weak finishAssistData:key data:nil];
                 });
}

- (void)saveAssistSelection:(NSDictionary*)args
                      reply:(void (^)(id, NSString*))reply {
  auto* target = base::apple::ObjCCast<NSDictionary>(
      _latest[@"contextual-assist-target"]);
  NSString* target_id = base::apple::ObjCCast<NSString>(args[@"targetId"]);
  NSString* state = base::apple::ObjCCast<NSString>(target[@"state"]);
  NSString* text = base::apple::ObjCCast<NSString>(target[@"context_text"]);
  if (![self assistMenuOpen] || !_browserPresented || args.count != 1 ||
      !target_id || ![target_id isEqualToString:_assistCaptureTarget] ||
      !text.length ||
      (![state isEqualToString:@"selection"] &&
       ![state isEqualToString:@"selection-field"])) {
    reply(nil, @"Reopen Assist on the selection.");
    return;
  }
  // Reuse the ID if the note lands but its acknowledgement is lost.
  if (!_assistCaptureId) {
    _assistCaptureId = base::SysUTF8ToNSString(
        base::Uuid::GenerateRandomV4().AsLowercaseString());
  }
  NSString* capture_id = _assistCaptureId;
  auto selection = base::DictValue()
                       .Set("text", base::SysNSStringToUTF8(text))
                       .Set("capture_id", base::SysNSStringToUTF8(capture_id));
  for (const auto& [from, to] :
       {std::pair{"app", "source_app"}, std::pair{"window_title", "source_title"},
        std::pair{"url", "source_url"}}) {
    auto* value =
        base::apple::ObjCCast<NSString>(target[base::SysUTF8ToNSString(from)]);
    if (value.length) {
      selection.Set(to, base::SysNSStringToUTF8(value));
    }
  }
  auto payload = base::DictValue()
                     .Set("operation", "save_selection")
                     .Set("selection", std::move(selection));
  if (_assistPresentation) {
    payload.Set("presentation", base::SysNSStringToUTF8(_assistPresentation));
  }
  __weak MagicanDesktopSurface* weak = self;
  [self requestAssistData:std::move(payload)
                    reply:^(id data, NSString* error) {
                    MagicanDesktopSurface* surface = weak;
                    if (surface && data &&
                        [surface->_assistCaptureId isEqualToString:capture_id]) {
                      surface->_assistCaptureId = nil;
                    }
                    reply(data, error);
                  }];
}

- (void)finishAssistData:(NSString*)request data:(id)data {
  id stored = _assistDataReplies[request];
  if (!stored) {
    return;
  }
  [_assistDataReplies removeObjectForKey:request];
  void (^reply)(id, NSString*) = stored;
  reply(data, data ? nil : @"Assist browser connection unavailable.");
}

- (void)retireAssistData {
  for (NSString* key in [_assistDataReplies.allKeys copy]) {
    [self finishAssistData:key data:nil];
  }
}

- (BOOL)assistMenuOpen {
  return _spec->kind == Kind::kAssist && _expanded && _wantsVisible &&
         _panel.visible && !_disposed;
}

- (void)hideAssistChip {
  if (_disposed || [self assistMenuOpen] || !_wantsVisible) {
    return;
  }
  [self hide];
}

- (void)showAssistChip:(const base::DictValue&)body {
  if (_disposed || _spec->kind != Kind::kAssist || [self assistMenuOpen]) {
    return;
  }
  NSPoint cursor = NSEvent.mouseLocation;
  NSScreen* screen = nil;
  for (NSScreen* candidate in NSScreen.screens) {
    if (NSMouseInRect(cursor, candidate.frame, NO)) {
      screen = candidate;
      break;
    }
  }
  if (!screen) {
    screen = NSScreen.screens.firstObject;
  }
  if (!screen) {
    return;
  }
  _boundTarget = magican::helpers::InsertionTargetFromBody(body);
  _screen = screen;
  _anchor = cursor;
  _expanded = NO;
  [_panel resizeAssistToFrame:FrameFor(*_spec, screen, false, _notifyHeight,
                                       cursor)];
  _browserPresented = YES;
  [self show];
  [self acceptBrowserEvent:@"contextual-assist-display"
                   payload:@{@"display" : @"chip"}];
  base::DictValue page;
  if (const auto* state = body.FindString("state")) {
    page.Set("state", *state);
  }
  if (const auto* name = body.FindString("app")) {
    page.Set("app", *name);
  }
  if (const auto* title = body.FindString("windowTitle")) {
    page.Set("window_title", *title);
  }
  if (const auto* source = body.FindString("source")) {
    page.Set("source", *source);
  }
  if (const auto* text = body.FindString("contextText");
      text && !text->empty()) {
    page.Set("context_text", *text);
  }
  if (const auto* action_id = body.FindString("actionId")) {
    page.Set("action_id", *action_id);
  }
  [self acceptBrowserEvent:@"contextual-assist-target"
                   payload:JSONValue(base::Value(std::move(page)))];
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
  if (_spec->kind == Kind::kHud && args &&
      [command isEqualToString:@"hud_attach_screen_context"]) {
    [self startCapture:args reply:reply];
    return;
  }
  if (_spec->kind == Kind::kNotify && args &&
      [command isEqualToString:@"notch_read_feed"]) {
    [self requestNotchRead:args reply:reply];
    return;
  }
  if (_spec->kind == Kind::kAssist &&
      [command isEqualToString:@"insert_contextual_text"]) {
    // The field may still match even though a different Assist panel opened
    // while the previous document was dispatching its insert.
    NSString* requested =
        base::apple::ObjCCast<NSString>(args[@"presentationId"]);
    if ((_assistPresentation.length || requested.length) &&
        ![_assistPresentation isEqualToString:requested]) {
      reply(@{@"ok" : @NO, @"reason" : @"This Assist presentation ended."},
            nil);
      return;
    }
    NSString* text = base::apple::ObjCCast<NSString>(args[@"text"]);
    [self insertContextualText:text reply:reply];
    return;
  }
  if (_spec->kind == Kind::kAssist && args &&
      [command isEqualToString:@"invoke_contextual_assist_action"]) {
    [self generateAssist:args reply:reply];
    return;
  }
  if (_spec->kind == Kind::kAssist && args) {
    if ([command isEqualToString:@"get_assist_personalities"] &&
        args.count == 0 && _browserPresented) {
      [self requestAssistData:base::DictValue().Set("operation", "personalities")
                        reply:reply];
      return;
    }
    if ([command isEqualToString:@"save_assist_selection"]) {
      [self saveAssistSelection:args reply:reply];
      return;
    }
  }
  if (_spec->kind == Kind::kAssist &&
      [command isEqualToString:@"get_contextual_assist_action_catalog"]) {
    [self requestAssistCatalog:reply];
    return;
  }
  if (_spec->kind == Kind::kAssist &&
      [command isEqualToString:@"get_config"]) {
    [self requestAssistConfig:reply];
    return;
  }
  if (_spec->kind == Kind::kAssist &&
      [command isEqualToString:@"get_contextual_assist_permission_status"]) {
    reply(@{@"axTrusted" : @(AXIsProcessTrusted())}, nil);
    return;
  }
  if (_spec->kind == Kind::kAssist &&
      [command isEqualToString:@"open_desktop_permission_settings"]) {
    NSString* key = base::apple::ObjCCast<NSString>(args[@"permissionKey"]);
    if (![key isEqualToString:@"accessibility"]) {
      reply(nil, @"Desktop surface command unavailable");
      return;
    }
    NSURL* url = [NSURL URLWithString:
                             @"x-apple.systempreferences:"
                             @"com.apple.preference.security?"
                             @"Privacy_Accessibility"];
    const BOOL opened = [NSWorkspace.sharedWorkspace openURL:url];
    reply(opened ? NSNull.null : nil,
          opened ? nil : @"Desktop surface command unavailable");
    return;
  }
  if (command && args &&
      [self forwardShellCommand:command args:args reply:reply]) {
    return;
  }
  id result = command && args ? [self invoke:command args:args] : nil;
  reply(result, result ? nil : @"Desktop surface command unavailable");
}
@end

// The desktop helper owns its own notification center, separate from the
// browser's website notifications. The request contains no inbox data.
@interface MagicanNeedsYouNotification
    : NSObject <UNUserNotificationCenterDelegate>
- (void)updateFromQueue:(const magican::helpers::NotchAnswerQueue*)queue;
- (NSDictionary*)arrival;
- (void)releaseAttempt:(NSString*)attempt;
- (void)publishTarget:
    (std::optional<magican::helpers::NotchAnswerQueue::NotificationTarget>)
        target;
- (void)retryUndeliveredAttempt:(NSString*)attempt
                         queue:(const magican::helpers::NotchAnswerQueue*)queue;
@end

@implementation MagicanNeedsYouNotification {
  NSString* _identifier;
  NSString* _arrivalId;
  NSString* _attempt;
  std::optional<magican::helpers::NotchAnswerQueue::NotificationTarget> _target;
}

- (void)removeRequest:(NSString*)identifier
               center:(UNUserNotificationCenter*)center {
  NSArray* ids = @[ identifier ];
  [center removePendingNotificationRequestsWithIdentifiers:ids];
  [center removeDeliveredNotificationsWithIdentifiers:ids];
}

- (NSDictionary*)arrival {
  return _arrivalId && _target ? @{
    @"claim" : _arrivalId,
    @"id" : base::SysUTF8ToNSString(_target->id),
    @"correlationId" : base::SysUTF8ToNSString(_target->correlation)
  }
                               : nil;
}

- (void)releaseArrival {
  NSDictionary* arrival = [self arrival];
  _arrivalId = nil;
  if (arrival) {
    magican::helpers::OnNeedsYouArrivalUnavailable(arrival);
  }
}

- (void)releaseAttempt:(NSString*)attempt {
  if ([_attempt isEqualToString:attempt]) {
    _attempt = nil;
    [self releaseArrival];
  }
}

- (void)deliverRequest:(NSString*)identifier
                center:(UNUserNotificationCenter*)center {
  if (![_identifier isEqualToString:identifier]) {
    return;
  }
  UNMutableNotificationContent* content =
      [[UNMutableNotificationContent alloc] init];
  content.title = @"Magican needs you";
  content.body = @"Open the request in Magican.";
  UNNotificationRequest* request =
      [UNNotificationRequest requestWithIdentifier:identifier
                                           content:content
                                           trigger:nil];
  void (^afterDelivery)(NSError* _Nullable) = ^(NSError* _Nullable error) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (![self->_identifier isEqualToString:identifier]) {
        if (!error) {
          [self removeRequest:identifier center:center];
        }
      } else if (error) {
        self->_identifier = nil;
        [self releaseArrival];
      }
    });
  };
  [center addNotificationRequest:request withCompletionHandler:afterDelivery];
}

- (void)updateFromQueue:(const magican::helpers::NotchAnswerQueue*)queue {
  auto target = queue ? queue->SelectNotificationTarget(_target) : std::nullopt;
  if (target != _target) {
    [self publishTarget:std::move(target)];
  }
}

- (void)publishTarget:
    (std::optional<magican::helpers::NotchAnswerQueue::NotificationTarget>)
        target {
  NSString* retainedArrival = target == _target ? _arrivalId : nil;
  _target = std::move(target);
  _arrivalId = nil;
  _attempt = nil;
  UNUserNotificationCenter* center =
      UNUserNotificationCenter.currentNotificationCenter;
  NSString* previous = _identifier;
  _identifier = nil;
  if (previous) {
    [self removeRequest:previous center:center];
  }
  if (!_target) {
    return;
  }
  if (center.delegate && center.delegate != self) {
    return;
  }
  center.delegate = self;
  NSString* identifier = NSUUID.UUID.UUIDString;
  _identifier = identifier;
  _arrivalId = retainedArrival ?: identifier;
  // This path runs only with Magican notifications enabled. macOS still
  // owns permission, including a user's decision to deny notification alerts.
  void (^afterAuthorization)(BOOL, NSError* _Nullable) =
      ^(BOOL granted, NSError* _Nullable error) {
        dispatch_async(dispatch_get_main_queue(), ^{
          if (![self->_identifier isEqualToString:identifier]) {
            return;
          }
          if (granted && !error) {
            [self deliverRequest:identifier center:center];
          } else {
            self->_identifier = nil;
            [self releaseArrival];
          }
        });
      };
  [center requestAuthorizationWithOptions:UNAuthorizationOptionAlert
                        completionHandler:afterAuthorization];
}

- (void)retryUndeliveredAttempt:(NSString*)attempt
                         queue:(const magican::helpers::NotchAnswerQueue*)queue {
  if (!queue || ![_attempt isEqualToString:attempt] || !_target ||
      queue->SelectNotificationTarget(_target) != _target) {
    return;
  }
  // Use a new OS identifier for the same pending item. The old click can
  // never be reused, and a later snapshot cannot retarget this retry.
  [self publishTarget:_target];
}

- (void)userNotificationCenter:(UNUserNotificationCenter*)center
       willPresentNotification:(UNNotification*)notification
         withCompletionHandler:
             (void (^)(UNNotificationPresentationOptions))completionHandler {
  NSString* identifier = notification.request.identifier;
  dispatch_async(dispatch_get_main_queue(), ^{
    completionHandler([self->_identifier isEqualToString:identifier]
                          ? UNNotificationPresentationOptionBanner |
                                UNNotificationPresentationOptionList
                          : 0);
  });
}

- (void)userNotificationCenter:(UNUserNotificationCenter*)center
    didReceiveNotificationResponse:(UNNotificationResponse*)response
             withCompletionHandler:(void (^)(void))completionHandler {
  NSString* identifier = response.notification.request.identifier;
  NSString* action = response.actionIdentifier;
  dispatch_async(dispatch_get_main_queue(), ^{
    if (self->_target && [self->_identifier isEqualToString:identifier] &&
        [action isEqualToString:UNNotificationDefaultActionIdentifier]) {
      const auto& target = *self->_target;
      self->_identifier = nil;
      [self removeRequest:identifier center:center];
      NSString* attempt = base::SysUTF8ToNSString(
          base::Uuid::GenerateRandomV4().AsLowercaseString());
      self->_attempt = attempt;
      if (!magican::helpers::QueueNotchAnswer(
              @{
                @"id" : base::SysUTF8ToNSString(target.id),
                @"correlationId" : base::SysUTF8ToNSString(target.correlation),
                @"kind" : @"open",
                @"attempt" : attempt
              },
              /*from_system_notification=*/true)) {
        magican::helpers::RetryUndeliveredNeedsYouNotification(attempt);
      }
    }
    completionHandler();
  });
}
@end

namespace magican::helpers {

namespace {

NSMutableDictionary<NSString*, MagicanDesktopSurface*>* __strong& Surfaces() {
  static NSMutableDictionary<NSString*, MagicanDesktopSurface*>* surfaces;
  return surfaces;
}

NotchAnswerQueue& NotchAnswers() {
  static base::NoDestructor<NotchAnswerQueue> queue;
  return *queue;
}

MagicanNeedsYouNotification* NeedsYouNotification() {
  static MagicanNeedsYouNotification* notification =
      [[MagicanNeedsYouNotification alloc] init];
  return notification;
}

void UpdateNeedsYouNotification(bool pending) {
  [NeedsYouNotification() updateFromQueue:pending ? &NotchAnswers() : nullptr];
}

id CurrentNeedsYouArrival() {
  return [NeedsYouNotification() arrival];
}

void OnNeedsYouArrivalUnavailable(NSDictionary* arrival) {
  MagicanDesktopSurface* publisher = Surfaces()[@"notify-overlay"];
  if ([publisher canDeliverNeedsYouNotification]) {
    [publisher acceptBrowserEvent:@"notch://arrival-unavailable"
                          payload:arrival];
  }
}

void RetryUndeliveredNeedsYouNotification(NSString* attempt) {
  MagicanDesktopSurface* publisher = Surfaces()[@"notify-overlay"];
  if ([publisher canDeliverNeedsYouNotification]) {
    [NeedsYouNotification() retryUndeliveredAttempt:attempt queue:&NotchAnswers()];
  }
}

NSArray* __strong& PublishedNotchRuns() {
  static NSArray* runs;
  return runs;
}

NSNumber* __strong& PublishedNotchCount() {
  static NSNumber* count;
  return count;
}

void ReportNotchAnswer(NSString* item,
                       NSString* attempt,
                       BOOL ok,
                       NSString* message);

NSString* const kNotchOpenUnconfirmed =
    @"Open was sent but could not be confirmed. Check the browser for the "
    @"Attention tab.";

void ClearNotchPublisher(bool retire_document) {
  UpdateNeedsYouNotification(false);
  if (retire_document) {
    for (const auto& open : NotchAnswers().RetireDocument()) {
      ReportNotchAnswer(base::SysUTF8ToNSString(open.item),
                        base::SysUTF8ToNSString(open.attempt), NO,
                        kNotchOpenUnconfirmed);
    }
  } else {
    NotchAnswers().Clear();
  }
  PublishedNotchRuns() = nil;
  PublishedNotchCount() = nil;
  MagicanDesktopSurface* orb = Surfaces()[@"magician-notch-orb"];
  [orb updateNotchInbox:@[] count:@0];
  [orb resetNotchRuns];
}

id GetNotchInbox() {
  return @{@"items" : JSONValue(NotchAnswers().VisibleInbox()) ?: @[]};
}

id DrainNotchAnswers() {
  return JSONValue(NotchAnswers().Drain());
}

std::optional<std::string> CommitNotchOpen(NSString* id,
                                           NSString* attempt,
                                           bool system_notifications_enabled) {
  return NotchAnswers().CommitOpen(base::SysNSStringToUTF8(id),
                                   base::SysNSStringToUTF8(attempt),
                                   system_notifications_enabled);
}

void ReportNotchAnswer(NSString* item,
                       NSString* attempt,
                       BOOL ok,
                       NSString* message) {
  MagicanDesktopSurface* orb = Surfaces()[@"magician-notch-orb"];
  [orb acceptBrowserEvent:@"notch://report"
                  payload:@{
                    @"id" : item,
                    @"attempt" : attempt,
                    @"ok" : @(ok),
                    @"message" : message ?: @""
                  }];
}

void ExpireNotchAnswer(NSString* item, NSString* attempt) {
  const auto outcome = NotchAnswers().Expire(base::SysNSStringToUTF8(item),
                                             base::SysNSStringToUTF8(attempt));
  switch (outcome) {
    case NotchAnswerQueue::Expiry::kNone:
      break;
    case NotchAnswerQueue::Expiry::kUndelivered:
      RetryUndeliveredNeedsYouNotification(attempt);
      ReportNotchAnswer(item, attempt, NO,
                        @"Attention did not respond. Try again.");
      break;
    case NotchAnswerQueue::Expiry::kOpenUnconfirmed:
      [NeedsYouNotification() releaseAttempt:attempt];
      ReportNotchAnswer(item, attempt, NO, kNotchOpenUnconfirmed);
      break;
  }
}

bool QueueNotchAnswer(NSDictionary* args, bool from_system_notification) {
  MagicanDesktopSurface* publisher = Surfaces()[@"notify-overlay"];
  if (!publisher || !publisher.browserPresented ||
      (from_system_notification && ![publisher canDeliverNeedsYouNotification])) {
    return false;
  }
  if (![NSJSONSerialization isValidJSONObject:args]) {
    return false;
  }
  NSData* data = [NSJSONSerialization dataWithJSONObject:args
                                                 options:0
                                                   error:nil];
  if (!data || data.length > 8 * 1024) {
    return false;
  }
  auto payload = base::JSONReader::ReadDict(
      std::string_view(static_cast<const char*>(data.bytes), data.length),
      base::JSON_PARSE_RFC);
  if (!payload ||
      !(from_system_notification ? NotchAnswers().EnqueueNotificationOpen(*payload)
                                : NotchAnswers().Enqueue(*payload))) {
    return false;
  }
  NSString* item = base::SysUTF8ToNSString(*payload->FindString("id"));
  NSString* attempt = base::SysUTF8ToNSString(*payload->FindString("attempt"));
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC),
                 dispatch_get_main_queue(), ^{
                   ExpireNotchAnswer(item, attempt);
                 });
  [publisher acceptBrowserEvent:@"notch://answer" payload:@{}];
  return true;
}

bool PublishNotchSummary(NSString* command, NSDictionary* args) {
  MagicanDesktopSurface* orb = Surfaces()[@"magician-notch-orb"];
  if ([command isEqualToString:@"notch_report"]) {
    NSString* item = base::apple::ObjCCast<NSString>(args[@"id"]);
    NSString* attempt = base::apple::ObjCCast<NSString>(args[@"attempt"]);
    NSNumber* ok = ReadBoolean(args[@"ok"]);
    NSString* message = base::apple::ObjCCast<NSString>(args[@"message"]);
    if (!item || item.length > 256 || !attempt || attempt.length != 36 || !ok ||
        (message && message.length > 1024) ||
        !NotchAnswers().Settle(base::SysNSStringToUTF8(item),
                               base::SysNSStringToUTF8(attempt),
                               ok.boolValue)) {
      return false;
    }
    if (!ok.boolValue) {
      [NeedsYouNotification() releaseAttempt:attempt];
    }
    ReportNotchAnswer(item, attempt, ok.boolValue, message);
    return true;
  }
  const bool runs = [command isEqualToString:@"publish_notch_runs"];
  NSArray* rows =
      base::apple::ObjCCast<NSArray>(args[runs ? @"runs" : @"items"]);
  if (!rows || rows.count > 128) {
    return false;
  }
  if (runs) {
    NSMutableDictionary<NSString*, NSDictionary*>* completion_rows = nil;
    NSNumber* completion_scope_revision = nil;
    if (args[@"completions"] || args[@"completionScopeRevision"]) {
      NSArray* completions = base::apple::ObjCCast<NSArray>(args[@"completions"]);
      completion_scope_revision = FiniteNumber(args[@"completionScopeRevision"]);
      const double scope_revision = completion_scope_revision.doubleValue;
      if (!completions || completions.count > kNotchCompletionLimit ||
          scope_revision < 1 ||
          scope_revision != std::floor(scope_revision)) {
        return false;
      }
      completion_rows = [[NSMutableDictionary alloc] init];
      for (id raw_row in completions) {
        NSDictionary* row = base::apple::ObjCCast<NSDictionary>(raw_row);
        NSString* run_id = base::apple::ObjCCast<NSString>(row[@"id"]);
        if (!run_id.length || run_id.length > 512 || completion_rows[run_id]) {
          return false;
        }
        if (!row[@"finishedAtMs"] && row.count == 1) {
          completion_rows[run_id] = @{@"id" : run_id};
          continue;
        }
        NSNumber* finished = FiniteNumber(row[@"finishedAtMs"]);
        NSString* title = base::apple::ObjCCast<NSString>(row[@"title"]);
        if (!finished || finished.doubleValue <= 0 ||
            finished.doubleValue != std::floor(finished.doubleValue) ||
            !title || title.length > 240 || row.count != 3) {
          return false;
        }
        completion_rows[run_id] = @{
          @"id" : run_id, @"finishedAtMs" : finished, @"title" : title
        };
      }
    }
    NSMutableArray<NSDictionary*>* waiting = [[NSMutableArray alloc] init];
    NSMutableArray<NSDictionary*>* other = [[NSMutableArray alloc] init];
    NSDictionary* overflow = nil;
    const double now = NotchRunNowMs();
    for (id row in rows) {
      NSDictionary* item = base::apple::ObjCCast<NSDictionary>(row);
      NSString* id_value = base::apple::ObjCCast<NSString>(item[@"id"]);
      NSString* state = base::apple::ObjCCast<NSString>(item[@"state"]);
      NSString* title = base::apple::ObjCCast<NSString>(item[@"title"]);
      if (!id_value || id_value.length > 256 || !state || !title ||
          title.length > 512 || ![@[
            @"needs_you", @"working", @"paused", @"failed", @"stopped", @"done"
          ] containsObject:state]) {
        return false;
      }
      NSMutableDictionary* selected =
          [@{@"id" : id_value, @"state" : state, @"title" : title} mutableCopy];
      if (NSString* avatar = base::apple::ObjCCast<NSString>(item[@"avatar"]);
          avatar && avatar.length <= 32) {
        selected[@"avatar"] = avatar;
      }
      if (NSString* color = base::apple::ObjCCast<NSString>(item[@"color"]);
          !NotchRunOverflow(selected) &&
          ![selected[@"avatar"] isEqualToString:@"✦"] &&
          IsNotchRunColor(color)) {
        selected[@"color"] = color;
      }
      if (NSNumber* working = ReadBoolean(item[@"working"])) {
        selected[@"working"] = working;
      }
      if (id raw_count = item[@"waitingCount"]) {
        NSNumber* count = FiniteNumber(raw_count);
        if (!count || count.doubleValue != count.intValue ||
            count.intValue < 0 || count.intValue > 10000) {
          return false;
        }
        selected[@"waitingCount"] = count;
      }
      if (id raw_finished = item[@"finishedAtMs"]) {
        NSNumber* finished = FiniteNumber(raw_finished);
        if (!finished || finished.doubleValue <= 0 ||
            std::floor(finished.doubleValue) != finished.doubleValue) {
          return false;
        }
        selected[@"finishedAtMs"] = finished;
      }
      if (!LiveNotchRun(selected, now, 0)) {
        continue;
      }
      if (NotchRunOverflow(selected)) {
        if (overflow) {
          return false;
        }
        overflow = [selected copy];
      } else if (NotchRunWaiting(selected)) {
        [waiting addObject:[selected copy]];
      } else {
        [other addObject:[selected copy]];
      }
    }
    [waiting addObjectsFromArray:other];
    if (waiting.count > kNotchRunAgentLimit) {
      [waiting removeObjectsInRange:NSMakeRange(
                                        kNotchRunAgentLimit,
                                        waiting.count - kNotchRunAgentLimit)];
    }
    if (overflow) {
      [waiting addObject:overflow];
    }
    PublishedNotchRuns() = [waiting copy];
    [orb updateNotchRunProjection:PublishedNotchRuns()
                       completions:completion_rows
                      scopeRevision:completion_scope_revision];
  } else {
    NSNumber* count = FiniteNumber(args[@"totalCount"]);
    if (args[@"totalCount"] && !count) {
      return false;
    }
    count = count ?: @(rows.count);
    if (count.doubleValue != count.intValue || count.intValue < 0) {
      return false;
    }
    // A badge with no rows is an empty second ear. Hide it until an ask
    // or a HITL item is actually in the list, and hide it again when the
    // list clears.
    if (rows.count == 0) {
      count = @0;
    }
    base::ListValue inbox;
    for (id row in rows) {
      NSDictionary* item = base::apple::ObjCCast<NSDictionary>(row);
      NSString* id_value = base::apple::ObjCCast<NSString>(item[@"id"]);
      NSString* prompt = base::apple::ObjCCast<NSString>(item[@"prompt"]);
      if (!id_value || id_value.length > 256 || !prompt ||
          prompt.length > 4096) {
        return false;
      }
      auto entry = base::DictValue()
                       .Set("id", base::SysNSStringToUTF8(id_value))
                       .Set("prompt", base::SysNSStringToUTF8(prompt))
                       .Set("inline", "open");
      if (NSString* correlation =
              base::apple::ObjCCast<NSString>(item[@"correlationId"]);
          correlation && correlation.length <= 256) {
        entry.Set("correlationId", base::SysNSStringToUTF8(correlation));
      }
      if ([ReadBoolean(item[@"systemPending"]) boolValue]) {
        entry.Set("systemPending", true);
      }
      inbox.Append(std::move(entry));
    }
    NotchAnswers().Publish(std::move(inbox));
    PublishedNotchCount() = count;
    MagicanDesktopSurface* publisher = Surfaces()[@"notify-overlay"];
    // A signed overlay that already reserved these launchers can let the OS
    // claim one exact row while the notch cannot present. Older overlay
    // documents continue to own all their launchers.
    NSArray* visible_inbox = JSONValue(NotchAnswers().VisibleInbox()) ?: @[];
    const bool notch_ready =
        orb && [orb publishNotchInbox:visible_inbox
                                count:PublishedNotchCount()];
    UpdateNeedsYouNotification(
        !notch_ready && [ReadBoolean(args[@"nativeArrival"]) boolValue] &&
        [publisher canDeliverNeedsYouNotification]);
    return true;
  }
  return true;
}

Message Failure(const Message& request, const char* code) {
  return {Message::Kind::kError,
          request.id,
          {},
          base::DictValue().Set("code", code)};
}

Message ScreenCaptureRefusal(const Message& request, const char* code) {
  ShowScreenCaptureFailure(code);
  return Failure(request, code);
}

bool ValidLease(const std::string& lease) {
  return !lease.empty() && lease.size() <= 64 &&
         base::ContainsOnlyChars(lease, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKL"
                                        "MNOPQRSTUVWXYZ0123456789-_");
}

std::optional<base::DictValue> NormalizeDraw(const base::DictValue& shape,
                                             NSScreen* current) {
#if defined(MAGICAN_HELPER_HAS_VOICE)
  base::ListValue displays;
  for (NSScreen* screen in NSScreen.screens) {
    const auto id = DisplayId(screen);
    const auto bounds = CGDisplayBounds(id);
    const double scale = screen.backingScaleFactor;
    displays.Append(
        base::DictValue()
            .Set("id", static_cast<double>(id))
            .Set("x", std::round(bounds.origin.x * scale))
            .Set("y", std::round(bounds.origin.y * scale))
            .Set("width", std::round(CGDisplayPixelsWide(id) * scale))
            .Set("height", std::round(CGDisplayPixelsHigh(id) * scale))
            .Set("scale", scale));
  }
  auto input = base::WriteJsonWithOptions(
      base::DictValue()
          .Set("shape", shape.Clone())
          .Set("displays", std::move(displays))
          .Set("current_display", static_cast<double>(DisplayId(current))),
      base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
  if (!input) {
    return std::nullopt;
  }
  std::vector<uint8_t> output(2 * 1024 * 1024);
  size_t size =
      magican_draw_normalize(reinterpret_cast<const uint8_t*>(input->data()),
                             input->size(), output.data(), output.size());
  if (!size || size > output.size()) {
    return std::nullopt;
  }
  return base::JSONReader::ReadDict(
      base::as_string_view(base::span(output).first(size)),
      base::JSON_PARSE_RFC);
#else
  return std::nullopt;
#endif
}

std::string Text(const base::DictValue& body, std::string_view key) {
  const auto* value = body.FindString(key);
  return value ? std::string(base::TrimWhitespaceASCII(*value, base::TRIM_ALL))
               : std::string();
}

bool AppExcluded(const base::DictValue& params, std::string_view app) {
  const auto* excluded = params.FindList("excluded_apps");
  if (!excluded) {
    return false;
  }
  for (const auto& item : *excluded) {
    if (item.is_string() &&
        base::EqualsCaseInsensitiveASCII(item.GetString(), app)) {
      return true;
    }
  }
  return false;
}

// A hotkey sets display menu and sends no target. An open that already has
// a state is the browser's follow-up, or an HTTP open, and is not read again.
bool UntargetedHotkey(const base::DictValue& params,
                      const base::DictValue& body) {
  const auto* display = params.FindString("display");
  if (!display || *display != "menu") {
    return false;
  }
  return !body.FindString("state") && !body.Find("hasSelection") &&
         !body.Find("editable") && !body.FindString("contextText");
}

std::string AssistState(const base::DictValue& body) {
  auto state = Text(body, "state");
  if (state == "selection" || state == "selection-field" || state == "draft" ||
      state == "empty-context" || state == "page-context" ||
      state == "empty-no-context" || state == "files" ||
      state == "admission-failed" || state == "secure") {
    return state;
  }
  const bool selection = body.FindBool("hasSelection").value_or(false);
  const bool editable = body.FindBool("editable").value_or(false);
  if (selection) {
    return editable ? "selection-field" : "selection";
  }
  return editable ? "empty-context" : "";
}

constexpr int64_t kChipPollNs = 300 * NSEC_PER_MSEC;

struct ChipWatch {
  base::Lock lock;
  bool started GUARDED_BY(lock) = false;
  bool running GUARDED_BY(lock) = false;
  bool paused GUARDED_BY(lock) = false;
  bool menu_open GUARDED_BY(lock) = false;
  bool reset GUARDED_BY(lock) = false;
  ChipPolicy policy GUARDED_BY(lock);
  std::string lease GUARDED_BY(lock);
  SurfaceStateCallback emit_state GUARDED_BY(lock);
  base::RepeatingCallback<void(Message)> emit_event GUARDED_BY(lock);
  // Touched only on the chip queue.
  ChipTrack track;
};

ChipWatch& GetChipWatch() {
  static base::NoDestructor<ChipWatch> watch;
  return *watch;
}

dispatch_queue_t ChipQueue() {
  static dispatch_queue_t queue;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    queue = dispatch_queue_create("ai.magicbeans.magican.assist-chip",
                                  DISPATCH_QUEUE_SERIAL);
  });
  return queue;
}

void PollAssistChip();

void ScheduleChipPoll() {
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, kChipPollNs), ChipQueue(), ^{
    PollAssistChip();
  });
}

void SetAssistMenuOpen(bool open) {
  auto& watch = GetChipWatch();
  base::AutoLock lock(watch.lock);
  if (watch.menu_open == open) {
    return;
  }
  watch.menu_open = open;
  watch.reset = true;
}

void DeliverChipOnMain(std::string lease,
                       ChipMotion motion,
                       base::DictValue body) {
  if (!NSThread.isMainThread) {
    return;
  }
  SurfaceStateCallback emit_state;
  base::RepeatingCallback<void(Message)> emit_event;
  {
    auto& watch = GetChipWatch();
    base::AutoLock lock(watch.lock);
    if (!watch.running || watch.paused || watch.menu_open ||
        watch.lease != lease) {
      return;
    }
    emit_state = watch.emit_state;
    emit_event = watch.emit_event;
  }
  MagicanDesktopSurface* surface = Surfaces()[@"contextual-assist"];
  NSString* lease_text = base::SysUTF8ToNSString(lease);
  if (surface && ![surface.lease isEqualToString:lease_text]) {
    return;
  }
  if (motion == ChipMotion::kHide) {
    [surface hideAssistChip];
    return;
  }
  if (motion != ChipMotion::kShow) {
    return;
  }
  if (!surface) {
    if (NSScreen.screens.count == 0) {
      return;
    }
    auto acquire = base::DictValue()
                       .Set("label", "contextual-assist")
                       .Set("lease", lease)
                       .Set("hidden", true);
    HandleSurfaceRequest({Message::Kind::kRequest, 0, "surface.acquire",
                          std::move(acquire)},
                         emit_state, emit_event);
    surface = Surfaces()[@"contextual-assist"];
  }
  if (!surface || ![surface.lease isEqualToString:lease_text]) {
    return;
  }
  [surface showAssistChip:body];
}

void PollAssistChip() {
  @autoreleasepool {
    bool reset = false;
    bool menu = false;
    bool run = false;
    bool paused = false;
    ChipPolicy policy;
    std::string lease;
    {
      auto& watch = GetChipWatch();
      base::AutoLock lock(watch.lock);
      reset = watch.reset;
      watch.reset = false;
      menu = watch.menu_open;
      run = watch.running;
      paused = watch.paused;
      policy = watch.policy;
      lease = watch.lease;
    }
    if (reset || menu) {
      GetChipWatch().track = {};
    }
    if (reset || menu || !run || paused || lease.empty()) {
      ScheduleChipPoll();
      return;
    }
    ChipSample sample;
    if (std::optional<FrontApp> front = ReadChipFrontmost(policy)) {
      sample = SampleChipTarget(*front, policy);
    }
    const ChipMotion motion =
        TrackChip(GetChipWatch().track, sample.show, sample.key,
                  base::TimeTicks::Now());
    if (motion == ChipMotion::kHold) {
      ScheduleChipPoll();
      return;
    }
    auto* owned = new base::DictValue(std::move(sample.body));
    auto* pending =
        new std::pair<std::string, ChipMotion>(std::move(lease), motion);
    dispatch_async(dispatch_get_main_queue(), ^{
      std::unique_ptr<std::pair<std::string, ChipMotion>> state(pending);
      std::unique_ptr<base::DictValue> body(owned);
      DeliverChipOnMain(std::move(state->first), state->second,
                        std::move(*body));
    });
    ScheduleChipPoll();
  }
}

bool SameChipPolicy(const ChipPolicy& left, const ChipPolicy& right) {
  return left.enabled == right.enabled &&
         left.show_on_selected_text == right.show_on_selected_text &&
         left.show_in_writable_fields == right.show_in_writable_fields &&
         left.explicit_hotkey_only == right.explicit_hotkey_only &&
         left.excluded_apps == right.excluded_apps;
}

void ApplyAssistWatch(
    const base::DictValue& params,
    const SurfaceStateCallback& emit_state,
    const base::RepeatingCallback<void(Message)>& emit_event) {
  const auto* lease = params.FindString("lease");
  if (!lease || !ValidLease(*lease)) {
    return;
  }
  MagicanDesktopSurface* surface = Surfaces()[@"contextual-assist"];
  if (surface &&
      ![surface.lease isEqualToString:base::SysUTF8ToNSString(*lease)]) {
    return;
  }
  const bool running = params.FindBool("running").value_or(false);
  const bool paused = params.FindBool("paused").value_or(false);
  ChipPolicy policy;
  if (running) {
    policy.enabled = params.FindBool("enabled").value_or(false);
    policy.show_on_selected_text =
        params.FindBool("show_on_selected_text").value_or(false);
    policy.show_in_writable_fields =
        params.FindBool("show_in_writable_fields").value_or(false);
    policy.explicit_hotkey_only =
        params.FindBool("explicit_hotkey_only").value_or(false);
    if (const auto* excluded = params.FindList("excluded_apps")) {
      for (const auto& item : *excluded) {
        if (item.is_string()) {
          policy.excluded_apps.push_back(item.GetString());
        }
      }
    }
  }
  bool start = false;
  {
    auto& watch = GetChipWatch();
    base::AutoLock lock(watch.lock);
    const bool changed =
        watch.running != running || watch.paused != paused ||
        watch.lease != *lease || !SameChipPolicy(watch.policy, policy);
    watch.running = running;
    watch.paused = paused;
    watch.lease = *lease;
    watch.policy = std::move(policy);
    watch.emit_state = emit_state;
    watch.emit_event = emit_event;
    if (changed) {
      watch.reset = true;
    }
    if (!watch.started && running) {
      watch.started = true;
      start = true;
    }
  }
  if (!running) {
    [surface hideAssistChip];
  }
  if (start) {
    dispatch_async(ChipQueue(), ^{
      PollAssistChip();
    });
  }
}

Message FinishAssistBrowserReply(const Message& request) {
  const auto& params = request.payload;
  const auto* label = params.FindString("label");
  const auto* lease = params.FindString("lease");
  const auto* request_id = params.FindString("id");
  if (!label || *label != "contextual-assist" || !lease || !request_id ||
      !ValidLease(*lease) ||
      !base::Uuid::ParseLowercase(*request_id).is_valid()) {
    return Failure(request, "invalid_assist_reply");
  }
  MagicanDesktopSurface* surface =
      Surfaces()[base::SysUTF8ToNSString(*label)];
  if (![surface.lease isEqualToString:base::SysUTF8ToNSString(*lease)]) {
    return Failure(request, "surface_lease_refused");
  }
  NSString* key = base::SysUTF8ToNSString(*request_id);
  if (request.name == kAssistCatalogResultEvent) {
    const auto* states = params.FindList("states");
    id payload = states ? JSONValue(base::Value(states->Clone())) : nil;
    [surface finishAssistCatalog:key states:payload];
  } else if (request.name == kAssistDataResultEvent) {
    const auto* data = params.FindDict("data");
    [surface finishAssistData:key data:(data ? JSONValue(*data) : nil)];
  } else {
    const bool ok = params.FindBool("ok").value_or(false);
    const auto* config = params.FindDict("config");
    id payload = config ? JSONValue(base::Value(config->Clone())) : nil;
    [surface finishAssistConfig:key ok:ok config:payload];
  }
  return {Message::Kind::kResult, request.id, {}, {}};
}

}  // namespace

void NoteAssistMenuOpen(bool open) {
  SetAssistMenuOpen(open);
}

Message ApplyHelperAppearance(const Message& request) {
  CHECK(NSThread.isMainThread);
  const auto& params = request.payload;
  const std::string* name = params.FindString("name");
  const std::string* motion = params.FindString("motion");
  const base::DictValue* tokens = params.FindDict("tokens");
  const std::optional<int> revision = params.FindInt("revision");
  if (!name || !motion || !tokens || !revision || *revision <= 0 ||
      params.size() != 4 || !HelperAppearanceName(*name) ||
      !HelperAppearanceMotion(*motion) || tokens->empty() ||
      tokens->size() > 64) {
    return Failure(request, "invalid_helper_appearance");
  }
  // A late copy of an older publish must not replace the theme or the
  // motion level the helper already applied.
  if (*revision <= AppliedAppearanceRevision()) {
    return {Message::Kind::kResult, request.id, {}, {}};
  }
  NSMutableDictionary<NSString*, NSString*>* bounded =
      [[NSMutableDictionary alloc] init];
  for (const auto [key, value] : *tokens) {
    const std::string* text = value.GetIfString();
    if (!text || !HelperAppearanceTokenKey(key) ||
        !HelperAppearanceTokenValue(*text)) {
      return Failure(request, "invalid_helper_appearance");
    }
    bounded[base::SysUTF8ToNSString(key)] = base::SysUTF8ToNSString(*text);
  }
  if (bounded.count != tokens->size()) {
    return Failure(request, "invalid_helper_appearance");
  }
  NSDictionary* updated = @{
    @"name" : base::SysUTF8ToNSString(*name),
    @"tokens" : [bounded copy],
    @"motion" : base::SysUTF8ToNSString(*motion),
  };
  AppliedAppearanceRevision() = *revision;
  if (![updated isEqual:HelperTheme()]) {
    HelperTheme() = updated;
    [NSNotificationCenter.defaultCenter
        postNotificationName:kThemeNotification
                      object:nil
                    userInfo:updated];
  }
  return {Message::Kind::kResult, request.id, {}, {}};
}

Message HandleSurfaceRequest(
    const Message& request,
    const SurfaceStateCallback& emit_state,
    const base::RepeatingCallback<void(Message)>& emit_event) {
  CHECK(NSThread.isMainThread);
  const auto& params = request.payload;
  if (request.name == "helper.appearance") {
    return ApplyHelperAppearance(request);
  }
  if (request.name == "desktop.ready") {
#if defined(MAGICAN_HELPER_HAS_VOICE)
    if (params.empty() && HasSurfaceAssets(false)) {
      return {Message::Kind::kResult,
              request.id,
              {},
              base::DictValue().Set("local_screen_capture",
                                    HelperDisplayCaptureSupported())};
    }
#endif
    return Failure(request, "desktop_bundle_unavailable");
  }
  if (request.name == kAssistComplete) {
    MagicanDesktopSurface* surface = Surfaces()[@"contextual-assist"];
    const auto* lease = params.FindString("lease");
    const bool accepted =
        lease &&
        [surface.lease isEqualToString:base::SysUTF8ToNSString(*lease)] &&
        [surface finishAssist:params];
    return {Message::Kind::kResult,
            request.id,
            {},
            base::DictValue().Set("accepted", accepted)};
  }
  if (request.name == "desktop.shell.complete") {
    const auto* label = params.FindString("label");
    const auto* lease = params.FindString("lease");
    const auto* id = params.FindString("id");
    const auto ok = params.FindBool("ok");
    if (!label || !lease || !id || !ok.has_value()) {
      return Failure(request, "invalid_shell_reply");
    }
    MagicanDesktopSurface* surface =
        Surfaces()[base::SysUTF8ToNSString(*label)];
    if (![surface.lease isEqualToString:base::SysUTF8ToNSString(*lease)]) {
      return Failure(request, "surface_lease_refused");
    }
    [surface finishShellCommand:base::SysUTF8ToNSString(*id) ok:*ok];
    return {Message::Kind::kResult, request.id, {}, {}};
  }
  if (request.name == "desktop.notch_read_part") {
    MagicanDesktopSurface* publisher = Surfaces()[@"notify-overlay"];
    const auto* lease = params.FindString("lease");
    if (!lease || !publisher.browserPresented ||
        ![publisher.lease isEqualToString:base::SysUTF8ToNSString(*lease)]) {
      return Failure(request, "surface_lease_refused");
    }
    [publisher acceptNotchReadPart:params];
    return {Message::Kind::kResult, request.id, {}, {}};
  }
  if (request.name == "hud.capture.complete") {
    MagicanDesktopSurface* surface = Surfaces()[@"overlay"];
    const auto* lease = params.FindString("lease");
    if (!lease ||
        ![surface.lease isEqualToString:base::SysUTF8ToNSString(*lease)]) {
      return Failure(request, "surface_lease_refused");
    }
    [surface finishCapture:params];
    return {Message::Kind::kResult, request.id, {}, {}};
  }

  if (request.name == kAssistWatchEvent) {
    ApplyAssistWatch(params, emit_state, emit_event);
    return {Message::Kind::kResult, request.id, {}, {}};
  }
  if (request.name == kAssistCatalogResultEvent ||
      request.name == kAssistConfigResultEvent ||
      request.name == kAssistDataResultEvent) {
    return FinishAssistBrowserReply(request);
  }

  if (request.name == "desktop.screen_picker_settle") {
    const auto* lease = params.FindString("lease");
    const auto* id = params.FindString("capture_id");
    const auto allow = params.FindBool("allow");
    if (!lease || !id || !allow ||
        ![Surfaces()[@"screen-region-picker"] settleLocalPicker:*id
                                                          lease:*lease
                                                          allow:*allow]) {
      return Failure(request, "screen_capture_superseded");
    }
    return {Message::Kind::kResult, request.id, {}, {}};
  }

  const bool picker = request.name == "desktop.screen_picker_open";
  const bool ask = request.name == "desktop.screen_capture_ask";
  if (picker || ask || request.name == "desktop.screen_capture_present") {
    const bool local_preview =
        (picker || ask) && params.FindBool("local_preview").value_or(false);
    const auto capture_refusal = [&](const char* code) {
      return local_preview ? Failure(request, code)
                           : ScreenCaptureRefusal(request, code);
    };
    const auto* lease = params.FindString("lease");
    const auto* capture_lease = params.FindString("capture_lease");
    const auto* capture_id = params.FindString("capture_id");
    const auto* request_id = params.FindString("request_id");
    const auto* capture = params.FindDict("capture");
    const auto* error = params.FindString("error");
    if (!lease || !ValidLease(*lease) ||
        ((picker || ask) &&
         (!capture_id || !base::Uuid::ParseLowercase(*capture_id).is_valid() ||
          !capture_lease || !ValidLease(*capture_lease) ||
          (ask && *lease != *capture_lease))) ||
        (!picker && !ask && ((!capture && !error) || (capture && error) ||
                             (error && !request_id)))) {
      return Failure(request, "invalid_screen_request");
    }
    if (ask || picker) {
      if (PendingScreenPresentation().hud_lease == *capture_lease) {
        MagicanDesktopSurface* previous = Surfaces()[@"screen-region-picker"];
        const auto retired = PendingScreenPresentation();
        [previous settleLocalPicker:retired.id lease:retired.hud_lease allow:NO];
        PendingScreenPresentation() = {};
        [previous hide];
      }
      if (!HelperDisplayCaptureSupported()) {
        return capture_refusal("screen_capture_unsupported");
      }
      if (!HasScreenRecordingGrant()) {
        return capture_refusal("screen_recording_unavailable");
      }
    } else if (request_id) {
      if (!PendingScreenPresentation().Take(*request_id, *lease)) {
        return Failure(request, "screen_capture_superseded");
      }
      if (error) {
        ShowScreenCaptureFailure(*error);
        return {Message::Kind::kResult, request.id, {}, {}};
      }
      if (!HasScreenRecordingGrant()) {
        return capture_refusal("screen_recording_unavailable");
      }
    }
    if (ask) {
      const auto display = CGMainDisplayID();
      NSScreen* screen = FindScreen(display, true);
      if (!screen) {
        return capture_refusal("display_unavailable");
      }
      if (!local_preview) {
        PendingScreenPresentation() = {*capture_id, *capture_lease};
      }
      const auto bounds = CGDisplayBounds(display);
      CaptureScreenForHud(
          screen, CGRectMake(0, 0, bounds.size.width, bounds.size.height),
          *capture_lease, *capture_id, emit_event);
      return {Message::Kind::kResult, request.id, {}, {}};
    }
    NSString* window_label = picker ? @"screen-region-picker" : @"overlay";
    NSString* lease_text = base::SysUTF8ToNSString(*lease);
    MagicanDesktopSurface* surface = Surfaces()[window_label];
    if (surface && ![surface.lease isEqualToString:lease_text]) {
      return picker || request_id ? capture_refusal("surface_owned")
                                  : Failure(request, "surface_owned");
    }
    if (surface && picker) {
      // Pick on the display beneath the cursor for this invocation.
      [surface dispose];
      [Surfaces() removeObjectForKey:window_label];
      surface = nil;
    }
    if (!surface) {
      auto result = HandleSurfaceRequest(
          {Message::Kind::kRequest, request.id, "surface.acquire",
           base::DictValue()
               .Set("label", base::SysNSStringToUTF8(window_label))
               .Set("lease", *lease)
               .Set("capture",
                    params.FindBool("capture_enabled").value_or(false))},
          emit_state, emit_event);
      if (result.kind != Message::Kind::kResult) {
        if (!local_preview && (picker || request_id)) {
          const auto* code = result.payload.FindString("code");
          ShowScreenCaptureFailure(code ? *code : "screen_surface_unavailable");
        }
        return result;
      }
      surface = Surfaces()[window_label];
    } else {
      if (params.FindBool("capture_enabled").value_or(false)) {
        surface.captureEnabled = YES;
      }
      surface.browserPresented = YES;
      [surface show];
    }
    if (!surface || [surface.state isEqualToString:@"failed"] ||
        (!picker && ![surface acceptBrowserEvent:@"screen-ask-capture"
                                         payload:JSONValue(*capture)])) {
      return picker || request_id
                 ? capture_refusal("screen_surface_unavailable")
                 : Failure(request, "screen_surface_unavailable");
    }
    if (picker) {
      PendingScreenPresentation() = {*capture_id, *capture_lease};
      [surface armPickerCapture:*capture_id
                          lease:*capture_lease
                   localPreview:local_preview];
    } else if (!request_id &&
               PendingScreenPresentation().hud_lease == *lease) {
      PendingScreenPresentation() = {};
    }
    return {Message::Kind::kResult, request.id, {}, {}};
  }

  if (request.name.starts_with("desktop.")) {
    const auto* body = params.FindDict("body");
    const auto* duty_lease = params.FindString("lease");
    if (!body || !duty_lease || !ValidLease(*duty_lease) ||
        NSScreen.screens.count == 0) {
      return Failure(request, "desktop_body_or_display_unavailable");
    }
    const bool assist = request.name == "desktop.assist_open";
    base::DictValue resolved_body;
    const base::DictValue* open_body = body;
    NSString* label = assist ? @"contextual-assist" : @"draw-overlay";
    MagicanDesktopSurface* surface = Surfaces()[label];
    std::optional<base::DictValue> draw;
    base::DictValue event;
    std::string state;
    bool excluded_handoff = false;
    // HTTP callers omit this and stay on the menu. The hotkey sets it.
    std::string display = "menu";
    if (assist) {
      auto refusal = [&](const char* reason) -> Message {
        return {Message::Kind::kResult,
                request.id,
                {},
                base::DictValue().Set("ok", false).Set("reason", reason)};
      };
      if (!params.FindBool("enabled").value_or(false)) {
        return refusal("disabled");
      }
      for (const auto* key : {"state", "app", "windowTitle", "url", "frameUrl",
                              "contextText", "source", "actionId", "display"}) {
        const auto* value = body->Find(key);
        if (value && !value->is_none() && !value->is_string()) {
          return Failure(request, "invalid_assist_payload");
        }
      }
      for (const auto* key : {"editable", "hasSelection"}) {
        const auto* value = body->Find(key);
        if (value && !value->is_none() && !value->is_bool()) {
          return Failure(request, "invalid_assist_payload");
        }
      }
      if (params.FindBool("excluded_app_handoff").value_or(false)) {
        if (!body->empty()) {
          return Failure(request, "invalid_assist_payload");
        }
        excluded_handoff = true;
        resolved_body.Set("state", "excluded");
        open_body = &resolved_body;
      } else if (UntargetedHotkey(params, *body)) {
        auto front = ReadFrontIdentity();
        if (!front || front->pid <= 0 || front->app.empty() ||
            front->pid == getpid() || front->bundle_id == kHelperBundleId) {
          return refusal("ineligible");
        }
        if (AppExcluded(params, front->app)) {
          // This is the explicit hotkey. Show only the handoff and never
          // collect the excluded app's text, window details or selection.
          excluded_handoff = true;
          resolved_body.Set("state", "excluded");
        } else {
          // Finder Automation is not approved on this helper yet.
          if (front->bundle_id == kFinderBundleId) {
            return refusal("ineligible");
          }
          CollectHotkeyTarget(*front);
          if (front->bundle_id == kBrowserBundleId) {
            if (front->window_title.empty() || front->window_key.empty()) {
              return refusal("ineligible");
            }
            if (!emit_event) {
              return refusal("ineligible");
            }
            base::DictValue payload;
            payload.Set("display", "menu");
            payload.Set("app", front->app);
            payload.Set("windowTitle", front->window_title);
            payload.Set("windowKey", front->window_key);
            payload.Set("bundleId", front->bundle_id);
            payload.Set("pid", front->pid);
            emit_event.Run({Message::Kind::kEvent, 0, kAssistProbeEvent,
                            std::move(payload)});
            return {Message::Kind::kResult,
                    request.id,
                    {},
                    base::DictValue().Set("ok", true).Set("deferred", true)};
          }
          if (!front->security_verified ||
              IsSecureTextRole(front->role, front->subrole)) {
            return refusal("ineligible");
          }
          HotkeyOpen open = DecideHotkey(*front);
          if (open.decision != HotkeyDecision::kOpen) {
            return refusal("ineligible");
          }
          AttachInsertionFields(open.body, *front);
          resolved_body = std::move(open.body);
        }
        open_body = &resolved_body;
      } else if (ClaimsBrowserAdmission(*open_body)) {
        // The queued body is a copy. A same-window document change cannot
        // revoke it, so BrowserAdmissionHolds does not open this.
        if (!BrowserAdmissionHolds(*open_body, FrontApp())) {
          return refusal("target_changed");
        }
      }
      if (!excluded_handoff && AppExcluded(params, Text(*open_body, "app"))) {
        return refusal("excluded_app");
      }
      state = excluded_handoff ? "excluded" : AssistState(*open_body);
      if (state.empty()) {
        return refusal("ineligible");
      }
      if (const auto* requested = params.FindString("display")) {
        if (*requested != "menu") {
          return refusal("ineligible");
        }
        display = "menu";
      }
      event.Set("state", state);
      for (const auto& [from, to] :
           {std::pair{"app", "app"}, std::pair{"windowTitle", "window_title"},
            std::pair{"url", "url"}, std::pair{"frameUrl", "frame_url"},
            std::pair{"contextText", "context_text"},
            std::pair{"source", "source"}, std::pair{"actionId", "action_id"},
            std::pair{"tabId", "browser_tab_id"},
            std::pair{"windowId", "browser_window_id"},
            std::pair{"windowRect", "window_rect"}}) {
        if (const auto* value = open_body->Find(from)) {
          event.Set(to, value->Clone());
        }
      }
      if (state == "admission-failed" &&
          open_body->FindBool("retryable").value_or(false)) {
        event.Set("retryable", true);
      }
      const auto context = Text(*open_body, "contextText");
      if (context.empty() || state == "admission-failed" || state == "secure") {
        event.Remove("context_text");
      } else {
        event.Set("context_text", context);
      }
    } else if (request.name == "desktop.coach_step") {
      if (assist || !surface || ![surface.lease isEqualToString:base::SysUTF8ToNSString(*duty_lease)]) {
        return Failure(request, "surface_owned");
      }
      const auto* step = body->FindDict("coach_step");
      if (!step || ![surface acceptCoachStep:*step]) {
        return Failure(request, "invalid_or_stale_coach_step");
      }
      return {Message::Kind::kResult, request.id, {}, base::DictValue().Set("ok", true)};
    } else if (request.name == "desktop.draw") {
      draw = NormalizeDraw(
          *body, surface.panel.screen ?: NSScreen.screens.firstObject);
      if (!draw) {
        return Failure(request, "invalid_draw_payload_or_bundle_unavailable");
      }
    } else if (request.name == "desktop.draw_status") {
      state = body->FindString("status")
                  ? base::ToLowerASCII(Text(*body, "status"))
                  : "working";
      if (state.empty()) {
        state = "idle";
      }
      auto canvas = Text(*body, "canvas_mode");
      auto rail = Text(*body, "rail");
      if ((state != "idle" && state != "working") ||
          (!canvas.empty() && canvas != "screen_overlay" &&
           canvas != "blackboard") ||
          (!rail.empty() && rail != "tutor" && rail != "copilot" &&
           rail != "follow")) {
        return Failure(request, "invalid_draw_status");
      }
      event.Set("status", state);
      for (auto key : {"session_id", "canvas_mode", "rail", "detail"}) {
        std::string value = Text(*body, key);
        if (!value.empty()) {
          if (std::string_view(key) == "detail" && value.size() > 120) {
            std::string shortened;
            base::TruncateUTF8ToByteSize(value, 120, &shortened);
            value = std::move(shortened);
          }
          event.Set(key, std::move(value));
        }
      }
    } else {
      return Failure(request, "unsupported_method");
    }

    if (!surface) {
      auto acquire = base::DictValue()
                         .Set("label", base::SysNSStringToUTF8(label))
                         .Set("lease", *duty_lease)
                         .Set("hidden", true);
      if (!assist) {
        acquire.Set("owner", "tutor");
      }
      auto result =
          HandleSurfaceRequest({Message::Kind::kRequest, request.id,
                                "surface.acquire", std::move(acquire)},
                               emit_state, emit_event);
      if (result.kind != Message::Kind::kResult) {
        return result;
      }
      surface = Surfaces()[label];
    }
    if (![surface.lease isEqualToString:base::SysUTF8ToNSString(*duty_lease)]) {
      return Failure(request, "surface_owned");
    }
    if (assist) {
      const auto* presentation = params.FindString("assist_presentation");
      if (presentation && !presentation->empty()) {
        event.Set("presentation_id", *presentation);
      }
      [surface placeAssist:*open_body
              presentation:presentation ? base::SysUTF8ToNSString(*presentation)
                                        : nil];
      [surface acceptBrowserEvent:@"contextual-assist-display"
                          payload:@{
                            @"display" : base::SysUTF8ToNSString(display)
                          }];
      const bool has_text = event.contains("context_text");
      [surface acceptBrowserEvent:@"contextual-assist-target"
                          payload:JSONValue(base::Value(std::move(event)))];
      std::string source = Text(*open_body, "source");
      return {Message::Kind::kResult,
              request.id,
              {},
              base::DictValue()
                  .Set("ok", true)
                  .Set("source", source.empty() ? "host_gateway" : source)
                  .Set("state", state)
                  .Set("has_context_text", has_text)};
    }
    if (draw) {
      if (![surface drawBatch:*draw]) {
        return Failure(request, "invalid_draw_batch");
      }
    } else {
      if (state == "working") {
        surface.browserPresented = YES;
        [surface show];
      }
      [surface acceptBrowserEvent:@"tutor-overlay-status"
                          payload:JSONValue(base::Value(std::move(event)))];
    }
    return {Message::Kind::kResult,
            request.id,
            {},
            base::DictValue().Set("ok", true)};
  }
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
    const auto notifications_enabled = params.FindBool("notifications_enabled");
    const auto attention_only = params.FindBool("attention_only");
    if (params.contains("notifications_enabled") &&
        (spec->kind != Kind::kNotify || !notifications_enabled.has_value())) {
      return Failure(request, "invalid_notification_preference");
    }
    if (params.contains("attention_only") &&
        (spec->kind != Kind::kOrb || !attention_only.has_value())) {
      return Failure(request, "invalid_attention_preference");
    }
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
    [surface setEventEmitter:emit_event];
    if (const auto dock = params.FindDouble("dock_y");
        spec->kind == Kind::kOrb && dock) {
      [surface setOrbDock:*dock];
    }
    surface.captureEnabled =
        spec->kind == Kind::kHud && params.FindBool("capture").value_or(false);
    surface.attentionOnly = attention_only.value_or(false);
    if (owner) {
      surface.drawOwner = base::SysUTF8ToNSString(*owner);
    }
    if (notifications_enabled.has_value()) {
      // A hidden, browser-owned publisher can later show its pending cards.
      // Seeding the preference here also prevents a flash before UI mount.
      surface.browserPresented = YES;
      [surface acceptBrowserEvent:@"notifications-enabled-changed"
                          payload:@(*notifications_enabled)];
    }
    if (spec->kind == Kind::kOrb) {
      surface.browserPresented = !params.FindBool("hidden").value_or(false);
      [surface updateNotchRuns:PublishedNotchRuns() ?: @[]];
      [surface updateNotchInbox:JSONValue(NotchAnswers().VisibleInbox()) ?: @[]
                          count:PublishedNotchCount() ?: @0];
    }
    if (!params.FindBool("hidden").value_or(false) && !surface.attentionOnly) {
      surface.browserPresented = YES;
      [surface show];
    }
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
  } else if (request.name == "surface.orb.composer") {
    if (spec->kind != Kind::kOrb || !surface.browserPresented) {
      return Failure(request, "orb_composer_unavailable");
    }
    if (const auto* composer = params.FindDict("composer")) {
      [surface applyOrbComposer:*composer];
    }
  } else if (request.name == "surface.orb.tray") {
    if (spec->kind != Kind::kOrb || !surface.browserPresented ||
        [surface.state isEqualToString:@"failed"]) {
      return Failure(request, "orb_tray_unavailable");
    }
    if (const auto* composer = params.FindDict("composer")) {
      [surface applyOrbComposer:*composer];
    }
    if (const auto* command = params.FindString("command")) {
      const auto expected = params.FindBool("expected");
      if (!expected || ![surface applyOrbTrayCommand:*command
                                            expected:*expected]) {
        return Failure(request, "orb_tray_changed");
      }
    }
    return {Message::Kind::kResult, request.id, {}, [surface orbTrayState]};
  } else if (request.name == "surface.orb.transition") {
    const auto* action = params.FindDict("transition");
    if (spec->kind != Kind::kOrb || !action ||
        ![surface applyOrbAction:*action]) {
      return Failure(request, "orb_transition_unavailable");
    }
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

void SetSurfaceBrowserPid(pid_t pid) {
  CHECK(NSThread.isMainThread);
  g_browser_pid = pid;
}

void CloseSurfaces() {
  CHECK(NSThread.isMainThread);
  PendingScreenPresentation() = {};
  NotchAnswers().Clear();
  for (MagicanDesktopSurface* surface in Surfaces().allValues) {
    [surface dispose];
  }
  Surfaces() = nil;
}

}  // namespace magican::helpers
