// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/window_capture_mac.h"

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/base64.h"
#include "base/strings/sys_string_conversions.h"
#include "chrome/browser/magican/helpers/desktop_duties.h"
#include "chrome/browser/magican/helpers/permission_preflight_mac.h"

namespace magican::helpers {
namespace {

CGWindowID FrontWindow(pid_t pid) {
  base::apple::ScopedCFTypeRef<CFArrayRef> windows(CGWindowListCopyWindowInfo(
      kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
      kCGNullWindowID));
  NSArray* descriptions = (__bridge NSArray*)windows.get();
  for (NSDictionary* description in descriptions) {
    if ([description[(__bridge NSString*)kCGWindowOwnerPID] intValue] == pid &&
        [description[(__bridge NSString*)kCGWindowLayer] intValue] == 0) {
      return
          [description[(__bridge NSString*)kCGWindowNumber] unsignedIntValue];
    }
  }
  return kCGNullWindowID;
}

API_AVAILABLE(macos(12.3))
std::optional<WindowCapture> EncodeWindow(SCWindow* window, CGImageRef image) {
  if (!image) {
    return std::nullopt;
  }
  NSMutableData* bytes = [NSMutableData data];
  base::apple::ScopedCFTypeRef<CGImageDestinationRef> png(
      CGImageDestinationCreateWithData((__bridge CFMutableDataRef)bytes,
                                       CFSTR("public.png"), 1, nullptr));
  if (!png) {
    return std::nullopt;
  }
  CGImageDestinationAddImage(png.get(), image, nullptr);
  if (!CGImageDestinationFinalize(png.get()) || !bytes.length ||
      bytes.length > kCaptureMaxBytes) {
    return std::nullopt;
  }

  CGRect frame = window.frame;
  CGDirectDisplayID display = kCGNullDirectDisplay;
  uint32_t count = 0;
  if (CGGetDisplaysWithPoint(
          CGPointMake(CGRectGetMidX(frame), CGRectGetMidY(frame)), 1, &display,
          &count) == kCGErrorSuccess &&
      count == 1) {
    base::apple::ScopedCFTypeRef<CGDisplayModeRef> mode(
        CGDisplayCopyDisplayMode(display));
    if (mode && CGDisplayModeGetWidth(mode.get()) > 0) {
      const double scale =
          static_cast<double>(CGDisplayModeGetPixelWidth(mode.get())) /
          CGDisplayModeGetWidth(mode.get());
      frame = CGRectApplyAffineTransform(
          frame, CGAffineTransformMakeScale(scale, scale));
    }
  }
  frame = CGRectIntegral(frame);
  auto rect = base::DictValue()
                  .Set("x", static_cast<int>(CGRectGetMinX(frame)))
                  .Set("y", static_cast<int>(CGRectGetMinY(frame)))
                  .Set("width", static_cast<int>(CGRectGetWidth(frame)))
                  .Set("height", static_cast<int>(CGRectGetHeight(frame)));
  auto metadata = base::DictValue()
                      .Set("mode", "region")
                      .Set("region_rect", std::move(rect));
  if (window.owningApplication.applicationName.length) {
    metadata.Set(
        "source_app",
        base::SysNSStringToUTF8([window.owningApplication.applicationName
            substringToIndex:std::min<NSUInteger>(window.owningApplication
                                                      .applicationName.length,
                                                  200)]));
  }
  if (window.title.length) {
    metadata.Set(
        "source_window_title",
        base::SysNSStringToUTF8([window.title
            substringToIndex:std::min<NSUInteger>(window.title.length, 200)]));
  }
  return WindowCapture{std::move(metadata),
                       base::Base64Encode(base::apple::NSDataToSpan(bytes))};
}

}  // namespace

std::optional<pid_t> FrontmostCapturableProcess() {
  const pid_t pid =
      NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
  if (pid <= 0 || pid == NSProcessInfo.processInfo.processIdentifier) {
    return std::nullopt;
  }
  return pid;
}

void CaptureFrontWindow(pid_t pid, WindowCaptureReply reply) {
  if (@available(macOS 14.0, *)) {
    const CGWindowID id = pid > 0 && HasScreenRecordingGrant()
                              ? FrontWindow(pid)
                              : kCGNullWindowID;
    if (id != kCGNullWindowID) {
      [SCShareableContent
          getShareableContentExcludingDesktopWindows:YES
                                 onScreenWindowsOnly:YES
                                   completionHandler:^(
                                       SCShareableContent* content,
                                       NSError* error) {
                                     SCWindow* target = nil;
                                     for (SCWindow* window in content.windows) {
                                       if (window.windowID == id &&
                                           window.owningApplication.processID ==
                                               pid &&
                                           window.windowLayer == 0) {
                                         target = window;
                                         break;
                                       }
                                     }
                                     const CGRect frame = target.frame;
                                     if (error || !target ||
                                         frame.size.width < 1 ||
                                         frame.size.height < 1 ||
                                         frame.size.width > 32'768 ||
                                         frame.size.height > 32'768 ||
                                         std::abs(frame.origin.x) > 100'000 ||
                                         std::abs(frame.origin.y) > 100'000 ||
                                         !std::isfinite(frame.size.width +
                                                        frame.size.height +
                                                        frame.origin.x +
                                                        frame.origin.y)) {
                                       reply(std::nullopt);
                                       return;
                                     }

                                     SCContentFilter* filter =
                                         [[SCContentFilter alloc]
                                             initWithDesktopIndependentWindow:
                                                 target];
                                     SCStreamConfiguration* configuration =
                                         [[SCStreamConfiguration alloc] init];
                                     const double scale = std::min(
                                         1.0,
                                         900.0 / std::max(frame.size.width,
                                                          frame.size.height));
                                     configuration.width =
                                         static_cast<size_t>(std::max(
                                             1.0, frame.size.width * scale));
                                     configuration.height =
                                         static_cast<size_t>(std::max(
                                             1.0, frame.size.height * scale));
                                     configuration.showsCursor = NO;
                                     configuration.ignoreShadowsSingleWindow =
                                         YES;
                                     [SCScreenshotManager
                                         captureImageWithFilter:filter
                                                  configuration:configuration
                                              completionHandler:^(
                                                  CGImageRef image,
                                                  NSError* failure) {
                                                reply(failure
                                                          ? std::nullopt
                                                          : EncodeWindow(
                                                                target, image));
                                              }];
                                   }];
      return;
    }
  }
  reply(std::nullopt);
}

}  // namespace magican::helpers
