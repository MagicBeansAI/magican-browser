// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#import "chrome/browser/magican/menus/contextual_assist_focus_mac.h"

#import <AppKit/AppKit.h>
#import <Security/Security.h>

#include "base/apple/scoped_cftyperef.h"
#include "base/functional/bind.h"
#include "base/no_destructor.h"

namespace magican::menus {

namespace {

bool IsSignedAssistApplication(NSRunningApplication* app) {
  if (!app || app.terminated ||
      !([app.bundleIdentifier
            isEqualToString:@"ai.magicbeans.magican.desktop"] ||
        [app.bundleIdentifier
            isEqualToString:@"ai.magicbeans.magican.desktop-helper"])) {
    return false;
  }
  static const base::NoDestructor<
      base::apple::ScopedCFTypeRef<SecRequirementRef>>
      requirement([] {
        base::apple::ScopedCFTypeRef<SecRequirementRef> result;
        if (SecRequirementCreateWithString(
                CFSTR("anchor apple generic and "
                      "certificate leaf[subject.OU] = \"5DA85B4AXM\" and "
                      "(identifier \"ai.magicbeans.magican.desktop\" or "
                      "identifier \"ai.magicbeans.magican.desktop-helper\")"),
                kSecCSDefaultFlags, result.InitializeInto()) != errSecSuccess) {
          result.reset();
        }
        return result;
      }());
  if (!*requirement) {
    return false;
  }

  const pid_t pid = app.processIdentifier;
  NSDate* launch_date = app.launchDate;
  if (!launch_date) {
    return false;
  }
  NSDictionary* attributes =
      @{(__bridge NSString*)kSecGuestAttributePid : @(pid)};
  base::apple::ScopedCFTypeRef<SecCodeRef> code;
  if (SecCodeCopyGuestWithAttributes(
          nullptr, (__bridge CFDictionaryRef)attributes, kSecCSDefaultFlags,
          code.InitializeInto()) != errSecSuccess ||
      SecCodeCheckValidity(code.get(), kSecCSNoNetworkAccess,
                           requirement->get()) != errSecSuccess) {
    return false;
  }
  NSRunningApplication* current =
      [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
  return !app.terminated && !current.terminated &&
         [current.launchDate isEqualToDate:launch_date];
}

bool IsAllowedActivation(NSRunningApplication* app) {
  return app && !app.terminated &&
         (app.processIdentifier ==
              NSProcessInfo.processInfo.processIdentifier ||
          IsSignedAssistApplication(app));
}

}  // namespace

bool HasMacCaptureFocus(gfx::NativeWindow window) {
  NSWindow* native = window.GetNativeNSWindow();
  return native && NSApp.active && NSApp.keyWindow == native &&
         native.isKeyWindow;
}

bool HasMacCaptureContinuity(gfx::NativeWindow window) {
  NSWindow* native = window.GetNativeNSWindow();
  if (!native || !native.visible || native.miniaturized ||
      !native.onActiveSpace) {
    return false;
  }
  if (HasMacCaptureFocus(window)) {
    return true;
  }
  if (NSApp.active) {
    return false;
  }
  NSWorkspace* workspace = NSWorkspace.sharedWorkspace;
  NSRunningApplication* frontmost = workspace.frontmostApplication;
  if (!IsSignedAssistApplication(frontmost)) {
    return false;
  }
  NSRunningApplication* current = workspace.frontmostApplication;
  return current && current.processIdentifier == frontmost.processIdentifier &&
         [current.launchDate isEqualToDate:frontmost.launchDate];
}

base::ScopedClosureRunner ObserveMacCaptureContinuityLoss(
    gfx::NativeWindow window,
    base::RepeatingClosure on_loss) {
  NSWindow* native = window.GetNativeNSWindow();
  if (!native) {
    return {};
  }
  __weak NSWindow* source = native;
  NSNotificationCenter* local = NSNotificationCenter.defaultCenter;
  NSNotificationCenter* workspace =
      NSWorkspace.sharedWorkspace.notificationCenter;
  id key = [local addObserverForName:NSWindowDidBecomeKeyNotification
                              object:nil
                               queue:nil
                          usingBlock:^(NSNotification* event) {
                            if (event.object != source) {
                              on_loss.Run();
                            }
                          }];
  id app = [workspace
      addObserverForName:NSWorkspaceDidActivateApplicationNotification
                  object:nil
                   queue:NSOperationQueue.mainQueue
              usingBlock:^(NSNotification* event) {
                // Check the process in the notification, even when the desktop
                // already changed again. A short intervening activation still
                // breaks this probe.
                if (!IsAllowedActivation(
                        event.userInfo[NSWorkspaceApplicationKey])) {
                  on_loss.Run();
                }
              }];
  return base::ScopedClosureRunner(base::BindOnce(
      [](id key, id app) {
        [NSNotificationCenter.defaultCenter removeObserver:key];
        [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:app];
      },
      key, app));
}

base::ScopedClosureRunner ObserveMacCaptureFocusLoss(
    gfx::NativeWindow window,
    base::RepeatingClosure on_inactive) {
  NSWindow* native = window.GetNativeNSWindow();
  if (!native) {
    return {};
  }
  NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
  void (^on_loss)(NSNotification*) = ^(NSNotification*) {
    on_inactive.Run();
  };
  id key_observer = [center addObserverForName:NSWindowDidResignKeyNotification
                                        object:native
                                         queue:nil
                                    usingBlock:on_loss];
  id app_observer =
      [center addObserverForName:NSApplicationDidResignActiveNotification
                          object:NSApp
                           queue:nil
                      usingBlock:on_loss];
  return base::ScopedClosureRunner(base::BindOnce(
      [](id key, id app) {
        NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
        [center removeObserver:key];
        [center removeObserver:app];
      },
      key_observer, app_observer));
}

}  // namespace magican::menus
