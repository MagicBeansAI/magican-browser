// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/url_handler_mac.h"

#import <AppKit/AppKit.h>
#import <Security/Security.h>

#include <utility>

#include "base/apple/bridging.h"
#include "base/apple/scoped_cftyperef.h"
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

namespace {

// Magican Desktop as Magic Beans signs it: the requirement
// contextual_assist_focus_mac.mm checks on a running process.
SecRequirementRef DesktopRequirement() {
  static const base::NoDestructor<
      base::apple::ScopedCFTypeRef<SecRequirementRef>>
      requirement([] {
        base::apple::ScopedCFTypeRef<SecRequirementRef> result;
        if (SecRequirementCreateWithString(
                CFSTR("anchor apple generic and "
                      "certificate leaf[subject.OU] = \"5DA85B4AXM\" and "
                      "identifier \"ai.magicbeans.magican.desktop\""),
                kSecCSDefaultFlags, result.InitializeInto()) != errSecSuccess) {
          result.reset();
        }
        return result;
      }());
  return requirement->get();
}

}  // namespace

bool IsSignedDesktopBundle(NSURL* bundle) {
  SecRequirementRef requirement = DesktopRequirement();
  if (!bundle || !requirement) {
    return false;
  }
  base::apple::ScopedCFTypeRef<SecStaticCodeRef> code;
  return SecStaticCodeCreateWithPath(base::apple::NSToCFPtrCast(bundle),
                                     kSecCSDefaultFlags,
                                     code.InitializeInto()) == errSecSuccess &&
         // The signature and its requirement, not a scan of every resource:
         // this runs on the UI thread for the link forward, and Desktop
         // bundles a large speech model.
         SecStaticCodeCheckValidity(
             code.get(),
             kSecCSCheckAllArchitectures | kSecCSDoNotValidateResources |
                 kSecCSNoNetworkAccess,
             requirement) == errSecSuccess;
}

bool IsSignedDesktopProcess(pid_t pid) {
  SecRequirementRef requirement = DesktopRequirement();
  if (pid <= 0 || !requirement) {
    return false;
  }
  NSDictionary* attributes =
      @{(__bridge NSString*)kSecGuestAttributePid : @(pid)};
  base::apple::ScopedCFTypeRef<SecCodeRef> code;
  return SecCodeCopyGuestWithAttributes(
             nullptr, (__bridge CFDictionaryRef)attributes, kSecCSDefaultFlags,
             code.InitializeInto()) == errSecSuccess &&
         SecCodeCheckValidity(code.get(), kSecCSNoNetworkAccess,
                              requirement) == errSecSuccess;
}

NSURL* SignedDesktopApplicationURL() {
  for (NSURL* candidate in
       [NSWorkspace.sharedWorkspace URLsForApplicationsWithBundleIdentifier:
                                        @"ai.magicbeans.magican.desktop"]) {
    NSString* path = candidate.path;
    if (!path || [path containsString:@"/.Trash/"] ||
        [path containsString:@"/.Trashes/"] ||
        [path containsString:@"/AppTranslocation/"]) {
      continue;
    }
    if (IsSignedDesktopBundle(candidate)) {
      return candidate;
    }
  }
  return nil;
}

void MacUrlHandler::OpenWithDesktopAsync(NSURL* url, OpenReply reply) {
  NSWorkspace* workspace = NSWorkspace.sharedWorkspace;
  NSURL* desktop = SignedDesktopApplicationURL();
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
