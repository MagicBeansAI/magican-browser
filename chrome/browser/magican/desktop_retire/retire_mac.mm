// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/desktop_retire/retire_mac.h"

#import <AppKit/AppKit.h>
#import <ServiceManagement/ServiceManagement.h>
#include <unistd.h>

#include "base/apple/foundation_util.h"
#include "base/strings/string_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/threading/platform_thread.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"

namespace magican::desktop_retire {
namespace {

// A polite quit first. Desktop cancels it (dock_quit_intercept.rs swizzles
// applicationShouldTerminate:), so a force quit follows.
constexpr base::TimeDelta kQuitGrace = base::Seconds(5);
constexpr base::TimeDelta kForceGrace = base::Seconds(3);
constexpr base::TimeDelta kExitPoll = base::Milliseconds(100);

NSString* DesktopBundleId() {
  return base::SysUTF8ToNSString(kDesktopBundleId);
}

bool IsOtherProcess(NSRunningApplication* app) {
  return app.processIdentifier != getpid();
}

// Bundled Desktop instances. +runningApplicationsWithBundleIdentifier: is
// safe off the main thread.
NSArray<NSRunningApplication*>* RunningDesktop() {
  NSMutableArray<NSRunningApplication*>* apps = [NSMutableArray array];
  for (NSRunningApplication* app in [NSRunningApplication
           runningApplicationsWithBundleIdentifier:DesktopBundleId()]) {
    if (IsOtherProcess(app) && !app.terminated) {
      [apps addObject:app];
    }
  }
  return apps;
}

bool WaitForDesktopExit(base::TimeDelta limit) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + limit;
  while (RunningDesktop().count > 0) {
    if (base::TimeTicks::Now() >= deadline) {
      return false;
    }
    base::PlatformThread::Sleep(kExitPoll);
  }
  return true;
}

}  // namespace

BundleProbe ProbeDesktopApps() {
  BundleProbe probe;
  NSString* desktop = DesktopBundleId();
  for (NSURL* url in [NSWorkspace.sharedWorkspace
           URLsForApplicationsWithBundleIdentifier:desktop]) {
    probe.registered.push_back(base::apple::NSURLToFilePath(url));
  }
  for (NSRunningApplication* app in NSWorkspace.sharedWorkspace
           .runningApplications) {
    if (!IsOtherProcess(app) || app.terminated) {
      continue;
    }
    const bool bundled = [app.bundleIdentifier isEqualToString:desktop];
    NSString* executable = app.executableURL.lastPathComponent;
    // An unbundled build (cargo run) has no bundle ID, only its name.
    const bool unbundled =
        !app.bundleIdentifier && executable &&
        IsDesktopExecutablePath(base::SysNSStringToUTF8(executable));
    if (!bundled && !unbundled) {
      continue;
    }
    probe.running = true;
    if (bundled && app.bundleURL) {
      probe.running_bundles.push_back(
          base::apple::NSURLToFilePath(app.bundleURL));
    }
  }
  return probe;
}

MacRetireOs::MacRetireOs() = default;
MacRetireOs::~MacRetireOs() = default;

std::optional<std::string> MacRetireOs::BundleIdentifier(
    const base::FilePath& bundle) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  // Not NSBundle: it caches by path, and a DMG drag can replace the bundle
  // at the same path while this process runs.
  NSURL* plist = base::apple::FilePathToNSURL(
      bundle.Append("Contents").Append("Info.plist"));
  NSDictionary* info = [NSDictionary dictionaryWithContentsOfURL:plist
                                                           error:nil];
  NSString* identifier =
      base::apple::ObjCCast<NSString>(info[@"CFBundleIdentifier"]);
  if (!identifier) {
    return std::nullopt;
  }
  return base::SysNSStringToUTF8(identifier);
}

bool MacRetireOs::DesktopRunning() {
  return RunningDesktop().count > 0;
}

bool MacRetireOs::QuitDesktop() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  for (NSRunningApplication* app in RunningDesktop()) {
    [app terminate];
  }
  if (WaitForDesktopExit(kQuitGrace)) {
    return true;
  }
  for (NSRunningApplication* app in RunningDesktop()) {
    [app forceTerminate];
  }
  return WaitForDesktopExit(kForceGrace);
}

std::optional<base::FilePath> MacRetireOs::MoveToTrash(
    const base::FilePath& bundle) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  NSURL* trashed = nil;
  if (![NSFileManager.defaultManager
            trashItemAtURL:base::apple::FilePathToNSURL(bundle)
          resultingItemURL:&trashed
                     error:nil] ||
      !trashed) {
    return std::nullopt;
  }
  return base::apple::NSURLToFilePath(trashed);
}

bool MacRetireOs::PutBack(const TrashedBundle& bundle) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  NSFileManager* files = NSFileManager.defaultManager;
  NSString* from = base::apple::FilePathToNSString(bundle.from);
  NSString* to = base::apple::FilePathToNSString(bundle.to);
  if ([files fileExistsAtPath:from] || ![files fileExistsAtPath:to]) {
    return false;
  }
  return [files moveItemAtPath:to toPath:from error:nil];
}

bool MacRetireOs::RegisterLoginItem() {
  SMAppService* service = SMAppService.mainAppService;
  if (service.status == SMAppServiceStatusEnabled) {
    return true;
  }
  return [service registerAndReturnError:nil];
}

bool MacRetireOs::UnregisterLoginItem() {
  return [SMAppService.mainAppService unregisterAndReturnError:nil];
}

runtime::LaunchctlRunner& MacRetireOs::Launchctl() {
  return launchctl_;
}

uid_t MacRetireOs::Uid() {
  return geteuid();
}

bool ShowConsentDialog(const ConsentText& text) {
  NSAlert* alert = [[NSAlert alloc] init];
  alert.alertStyle = NSAlertStyleInformational;
  alert.messageText = base::SysUTF8ToNSString(text.title);
  alert.informativeText = base::SysUTF8ToNSString(text.message);
  [alert addButtonWithTitle:base::SysUTF8ToNSString(text.accept)];
  NSButton* decline =
      [alert addButtonWithTitle:base::SysUTF8ToNSString(text.decline)];
  // Escape declines: nothing changes without an explicit yes.
  decline.keyEquivalent = @"\033";
  return [alert runModal] == NSAlertFirstButtonReturn;
}

void ShowRetireNotice(const std::string& title,
                      const std::vector<std::string>& lines) {
  NSAlert* alert = [[NSAlert alloc] init];
  alert.alertStyle = NSAlertStyleWarning;
  alert.messageText = base::SysUTF8ToNSString(title);
  alert.informativeText =
      base::SysUTF8ToNSString(base::JoinString(lines, "\n\n"));
  [alert addButtonWithTitle:@"OK"];
  [alert runModal];
}

}  // namespace magican::desktop_retire
