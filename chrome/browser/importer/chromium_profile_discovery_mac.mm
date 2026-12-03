// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_profile_discovery.h"

#import <AppKit/AppKit.h>

#include "base/strings/sys_string_conversions.h"

namespace importer {

std::string GetDefaultBrowserBundleId() {
  @autoreleasepool {
    NSURL* http_url = [NSURL URLWithString:@"http://example.com/"];
    NSURL* app_url =
        [NSWorkspace.sharedWorkspace URLForApplicationToOpenURL:http_url];
    if (!app_url) {
      return std::string();
    }
    NSString* bundle_id = [NSBundle bundleWithURL:app_url].bundleIdentifier;
    return bundle_id ? base::SysNSStringToUTF8(bundle_id) : std::string();
  }
}

bool IsBundleRunning(std::string_view bundle_id) {
  if (bundle_id.empty()) {
    return false;
  }
  @autoreleasepool {
    NSArray<NSRunningApplication*>* apps = [NSRunningApplication
        runningApplicationsWithBundleIdentifier:base::SysUTF8ToNSString(
                                                    bundle_id)];
    return apps.count > 0;
  }
}

}  // namespace importer
