// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/url_handler_mac.h"

#import <AppKit/AppKit.h>

#include <utility>

#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/no_destructor.h"
#include "base/strings/sys_string_conversions.h"

namespace magican::os {

OsAvailability MacUrlHandler::Availability() const {
  return OsAvailability::kSupported;
}

OsResult<void> MacUrlHandler::Open(const GURL& url) {
  if (!url.is_valid()) {
    return base::unexpected(OsFailure{OsError::kInvalidArgument, {}});
  }
  NSURL* native_url = [NSURL URLWithString:base::SysUTF8ToNSString(url.spec())];
  if (![NSWorkspace.sharedWorkspace openURL:native_url]) {
    return base::unexpected(OsFailure{OsError::kUnavailable, {}});
  }
  return {};
}

void MacUrlHandler::OpenAsync(NSURL* url, OpenReply reply) {
  auto completion =
      base::MakeRefCounted<base::RefCountedData<OpenReply>>(std::move(reply));
  [NSWorkspace.sharedWorkspace
                openURL:url
          configuration:[NSWorkspaceOpenConfiguration configuration]
      completionHandler:^(NSRunningApplication*, NSError* error) {
        if (error) {
          std::move(completion->data)
              .Run(base::unexpected(OsFailure{OsError::kUnavailable, {}}));
        } else {
          std::move(completion->data).Run(OsResult<void>());
        }
      }];
}

void MacUrlHandler::OpenWithDesktopAsync(NSURL* url, OpenReply reply) {
  NSWorkspace* workspace = NSWorkspace.sharedWorkspace;
  NSURL* desktop = [workspace URLsForApplicationsWithBundleIdentifier:
                                  @"ai.magicbeans.magican.desktop"]
                       .firstObject;
  if (!url || !desktop) {
    std::move(reply).Run(
        base::unexpected(OsFailure{OsError::kUnavailable, {}}));
    return;
  }
  auto completion =
      base::MakeRefCounted<base::RefCountedData<OpenReply>>(std::move(reply));
  [workspace openURLs:@[ url ]
      withApplicationAtURL:desktop
             configuration:[NSWorkspaceOpenConfiguration configuration]
         completionHandler:^(NSRunningApplication*, NSError* error) {
           if (error) {
             std::move(completion->data)
                 .Run(base::unexpected(OsFailure{OsError::kUnavailable, {}}));
           } else {
             std::move(completion->data).Run(OsResult<void>());
           }
         }];
}

MacUrlHandler& BrowserUrlHandler() {
  static base::NoDestructor<MacUrlHandler> handler;
  return *handler;
}

}  // namespace magican::os
