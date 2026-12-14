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
#include "base/memory/ref_counted.h"
#include "base/no_destructor.h"
#include "base/strings/sys_string_conversions.h"
#include "chrome/browser/magican/helpers/desktop_duties.h"
#include "chrome/browser/magican/helpers/permission_preflight_mac.h"

namespace magican::helpers {
namespace {

CGWindowID FrontWindow(base::ProcessId pid) {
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

std::optional<std::string> EncodePng(CGImageRef image) {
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
  return base::Base64Encode(base::apple::NSDataToSpan(bytes));
}

API_AVAILABLE(macos(12.3))
std::optional<os::WindowCapture> EncodeWindow(SCWindow* window,
                                              CGImageRef image) {
  auto png = EncodePng(image);
  if (!png) {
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
  return os::WindowCapture{std::move(metadata), std::move(*png)};
}

class HelperWindowCapture final : public os::Capture {
 public:
  os::OsAvailability Availability() const override {
    if (@available(macOS 14.0, *)) {
      return os::OsAvailability::kSupported;
    }
    return os::OsAvailability::kUnsupported;
  }

  os::OsResult<base::ProcessId> FrontmostWindowOwner() const override;
  void CaptureFrontWindow(base::ProcessId pid,
                          WindowReply reply) const override;
};

os::OsResult<base::ProcessId> HelperWindowCapture::FrontmostWindowOwner()
    const {
  const base::ProcessId pid =
      NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
  if (pid <= 0 || pid == NSProcessInfo.processInfo.processIdentifier) {
    return base::unexpected(os::OsFailure{os::OsError::kUnavailable, {}});
  }
  return pid;
}

void HelperWindowCapture::CaptureFrontWindow(base::ProcessId pid,
                                             WindowReply reply) const {
  if (Availability() == os::OsAvailability::kUnsupported) {
    os::Capture::CaptureFrontWindow(pid, std::move(reply));
    return;
  }
  const auto completion =
      base::MakeRefCounted<base::RefCountedData<WindowReply>>(std::move(reply));
  auto finish = ^(std::optional<os::WindowCapture> result) {
    if (result) {
      std::move(completion->data).Run(std::move(*result));
    } else {
      std::move(completion->data)
          .Run(base::unexpected(os::OsFailure{os::OsError::kUnavailable, {}}));
    }
  };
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
                                       finish(std::nullopt);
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
                                                finish(failure ? std::nullopt
                                                               : EncodeWindow(
                                                                     target,
                                                                     image));
                                              }];
                                   }];
      return;
    }
  }
  finish(std::nullopt);
}

}  // namespace

const os::Capture& HelperCapture() {
  static const base::NoDestructor<HelperWindowCapture> capture;
  return *capture;
}

bool HelperDisplayCaptureSupported() {
  if (@available(macOS 14.0, *)) {
    return NSClassFromString(@"SCScreenshotManager") != Nil;
  }
  return false;
}

void CaptureHelperDisplay(CGDirectDisplayID display,
                          CGRect display_bounds,
                          CGRect source,
                          double scale,
                          os::Capture::WindowReply reply,
                          base::RepeatingCallback<bool()> may_capture) {
  if (@available(macOS 14.0, *)) {
    if (HasScreenRecordingGrant() && display != kCGNullDirectDisplay &&
        CGRectEqualToRect(CGDisplayBounds(display), display_bounds) &&
        CGRectGetWidth(source) >= 1 && CGRectGetHeight(source) >= 1 &&
        CGRectContainsRect(CGRectMake(0, 0, display_bounds.size.width,
                                      display_bounds.size.height), source) &&
        std::isfinite(scale) && scale > 0) {
      const auto completion = base::MakeRefCounted<
          base::RefCountedData<os::Capture::WindowReply>>(std::move(reply));
      [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                                 onScreenWindowsOnly:YES
                                                   completionHandler:^(
          SCShareableContent* content, NSError* error) {
        SCDisplay* target = nil;
        for (SCDisplay* candidate in content.displays) {
          if (candidate.displayID == display) {
            target = candidate;
            break;
          }
        }
        if (error || !target ||
            !CGRectEqualToRect(CGDisplayBounds(display), display_bounds) ||
            !HasScreenRecordingGrant() || (may_capture && !may_capture.Run())) {
          std::move(completion->data).Run(
              base::unexpected(os::OsFailure{os::OsError::kUnavailable, {}}));
          return;
        }
        NSMutableArray<SCRunningApplication*>* excluded =
            [[NSMutableArray alloc] init];
        for (SCRunningApplication* app in content.applications) {
          if (app.processID == NSProcessInfo.processInfo.processIdentifier) {
            [excluded addObject:app];
          }
        }
        SCContentFilter* filter = [[SCContentFilter alloc]
            initWithDisplay:target excludingApplications:excluded
            exceptingWindows:@[]];
        SCStreamConfiguration* configuration =
            [[SCStreamConfiguration alloc] init];
        configuration.sourceRect = source;
        const double width = CGRectGetWidth(source);
        const double height = CGRectGetHeight(source);
        const double output_scale = std::min(
            {scale, 900.0 / std::max(width, height),
             std::sqrt(280'000.0 / (width * height))});
        configuration.width = static_cast<size_t>(
            std::max(1.0, std::floor(width * output_scale)));
        configuration.height = static_cast<size_t>(
            std::max(1.0, std::floor(height * output_scale)));
        configuration.showsCursor = NO;
        if (may_capture && !may_capture.Run()) {
          std::move(completion->data)
              .Run(base::unexpected(
                  os::OsFailure{os::OsError::kUnavailable, {}}));
          return;
        }
        [SCScreenshotManager
            captureImageWithFilter:filter
                     configuration:configuration
                 completionHandler:^(CGImageRef image, NSError* failure) {
                   auto png = failure || (may_capture && !may_capture.Run())
                                  ? std::nullopt
                                  : EncodePng(image);
                   if (!png || !HasScreenRecordingGrant() ||
                       !CGRectEqualToRect(CGDisplayBounds(display),
                                          display_bounds)) {
                     std::move(completion->data)
                         .Run(base::unexpected(
                             os::OsFailure{os::OsError::kUnavailable, {}}));
                     return;
                   }
                   const CGRect global = CGRectIntegral(CGRectMake(
                       (display_bounds.origin.x + source.origin.x) * scale,
                       (display_bounds.origin.y + source.origin.y) * scale,
                       width * scale, height * scale));
                   auto rect =
                       base::DictValue()
                           .Set("x", static_cast<int>(CGRectGetMinX(global)))
                           .Set("y", static_cast<int>(CGRectGetMinY(global)))
                           .Set("width",
                                static_cast<int>(CGRectGetWidth(global)))
                           .Set("height",
                                static_cast<int>(CGRectGetHeight(global)));
                   std::move(completion->data)
                       .Run(os::WindowCapture{
                           base::DictValue().Set("region_rect",
                                                 std::move(rect)),
                           std::move(*png)});
                 }];
      }];
      return;
    }
  }
  std::move(reply).Run(
      base::unexpected(os::OsFailure{os::OsError::kUnavailable, {}}));
}

}  // namespace magican::helpers
