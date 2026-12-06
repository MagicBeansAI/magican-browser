// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/desktop_retire/retire_mac.h"

#import <AppKit/AppKit.h>
#import <ServiceManagement/ServiceManagement.h>
#include <unistd.h>

#include <utility>

#include "base/apple/foundation_util.h"
#include "base/check.h"
#include "base/mac/mac_util.h"
#include "base/strings/string_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/threading/platform_thread.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "chrome/browser/magican/os/login_item_mutation.h"
#include "chrome/browser/magican/os/url_handler_mac.h"
#include "chrome/grit/generated_resources.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/l10n/l10n_util_mac.h"
#include "ui/strings/grit/ui_strings.h"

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

// Running Desktop instances whose process carries Magic Beans' signature,
// checked on the process, not on the bundle path (Fable r2-2, r3-1).
// +runningApplicationsWithBundleIdentifier: is safe off the main thread.
NSArray<NSRunningApplication*>* RunningDesktop() {
  NSMutableArray<NSRunningApplication*>* apps = [NSMutableArray array];
  for (NSRunningApplication* app in [NSRunningApplication
           runningApplicationsWithBundleIdentifier:DesktopBundleId()]) {
    if (IsOtherProcess(app) && !app.terminated &&
        magican::os::IsSignedDesktopProcess(app.processIdentifier)) {
      [apps addObject:app];
    }
  }
  return apps;
}

std::u16string ConsentLineText(ConsentLine line,
                               const ConsentContent& content) {
  switch (line) {
    case ConsentLine::kQuitAndTrash:
      return l10n_util::GetStringUTF16(
          IDS_MAGICAN_RETIRE_DESKTOP_QUIT_AND_TRASH);
    case ConsentLine::kTrash:
      return l10n_util::GetStringUTF16(IDS_MAGICAN_RETIRE_DESKTOP_TRASH);
    case ConsentLine::kQuit:
      return l10n_util::GetStringUTF16(IDS_MAGICAN_RETIRE_DESKTOP_QUIT);
    case ConsentLine::kLeftovers:
      return l10n_util::GetStringUTF16(IDS_MAGICAN_RETIRE_DESKTOP_LEFTOVERS);
    case ConsentLine::kLoginItemReplaced:
      return l10n_util::GetStringUTF16(
          IDS_MAGICAN_RETIRE_DESKTOP_LOGIN_ITEM_REPLACED);
    case ConsentLine::kLoginItemRemoved:
      return l10n_util::GetStringUTF16(
          IDS_MAGICAN_RETIRE_DESKTOP_LOGIN_ITEM_REMOVED);
    case ConsentLine::kServiceRestart:
      return l10n_util::GetStringUTF16(
          IDS_MAGICAN_RETIRE_DESKTOP_SERVICE_RESTART);
    case ConsentLine::kBrowserRestart:
      return l10n_util::GetStringUTF16(
          IDS_MAGICAN_RETIRE_DESKTOP_BROWSER_RESTART);
    case ConsentLine::kPermissions:
      return l10n_util::GetStringUTF16(IDS_MAGICAN_RETIRE_DESKTOP_PERMISSIONS);
    case ConsentLine::kUnverifiedCopies: {
      std::vector<std::u16string> paths;
      for (const std::string& path : content.unverified) {
        paths.push_back(base::UTF8ToUTF16(path));
      }
      std::u16string list = base::JoinString(paths, u", ");
      if (content.more_unverified) {
        list += u", \u2026";
      }
      return l10n_util::GetStringFUTF16(IDS_MAGICAN_RETIRE_DESKTOP_UNVERIFIED,
                                        list);
    }
    case ConsentLine::kUnverifiedRunning:
      return l10n_util::GetStringUTF16(
          IDS_MAGICAN_RETIRE_DESKTOP_UNVERIFIED_RUNNING);
    case ConsentLine::kLeftInPlace: {
      std::vector<std::u16string> paths;
      // Already DialogPath()-safe: no control or bidi characters, bounded.
      for (const std::string& path : content.left_in_place) {
        paths.push_back(base::UTF8ToUTF16(path));
      }
      std::u16string list = base::JoinString(paths, u", ");
      if (content.more_left_in_place) {
        list += u", \u2026";
      }
      return l10n_util::GetStringFUTF16(
          IDS_MAGICAN_RETIRE_DESKTOP_LEFT_IN_PLACE, list);
    }
  }
  return std::u16string();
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
    RunningDesktopApp running;
    running.pid = app.processIdentifier;
    if (bundled && app.bundleURL) {
      running.bundle = base::apple::NSURLToFilePath(app.bundleURL);
    }
    probe.running.push_back(std::move(running));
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

bool MacRetireOs::IsSignedDesktop(const base::FilePath& bundle) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  return magican::os::IsSignedDesktopBundle(
      base::apple::FilePathToNSURL(bundle));
}

bool MacRetireOs::IsSignedDesktopProcess(pid_t pid) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  return magican::os::IsSignedDesktopProcess(pid);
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
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::FilePath bundle =
      base::apple::NSStringToFilePath(NSBundle.mainBundle.bundlePath);
  if (bundle.empty()) {
    return false;
  }
  SMAppService* service = SMAppService.mainAppService;
  const bool enabled = service.status == SMAppServiceStatusEnabled;
  const HiddenLoginItem plan = PlanHiddenLoginItem(enabled);
  // The plan never registers. Two login owners would start two copies.
  CHECK(!plan.call_register);
  const bool installed =
      plan.install_hidden &&
      base::mac::AddToLoginItems(bundle, /*hide_on_startup=*/true);
  // A failed insert is not success, and it does not drop the service.
  const bool adopted = RemoveServiceAfterHiddenInstall(plan, installed)
                           ? [service unregisterAndReturnError:nil]
                           : installed;
  if (installed) {
    os::NoteMacLoginItemAdopted();
  }
  return adopted;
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

bool ShowConsentDialog(const ConsentContent& content) {
  std::vector<std::u16string> lines;
  for (ConsentLine line : content.lines) {
    lines.push_back(ConsentLineText(line, content));
  }
  NSAlert* alert = [[NSAlert alloc] init];
  alert.alertStyle = NSAlertStyleInformational;
  alert.messageText = base::SysUTF16ToNSString(
      l10n_util::GetStringUTF16(IDS_MAGICAN_RETIRE_DESKTOP_TITLE));
  alert.informativeText =
      base::SysUTF16ToNSString(base::JoinString(lines, u"\n\n"));
  [alert addButtonWithTitle:base::SysUTF16ToNSString(l10n_util::GetStringUTF16(
                                IDS_MAGICAN_RETIRE_DESKTOP_REPLACE))];
  NSButton* decline = [alert
      addButtonWithTitle:base::SysUTF16ToNSString(l10n_util::GetStringUTF16(
                             IDS_MAGICAN_RETIRE_DESKTOP_NOT_NOW))];
  // Escape declines: nothing changes without an explicit yes.
  decline.keyEquivalent = @"\033";
  return [alert runModal] == NSAlertFirstButtonReturn;
}

void ShowUnverifiedNotice(const ConsentContent& content) {
  std::vector<std::u16string> lines;
  for (ConsentLine line : content.lines) {
    lines.push_back(ConsentLineText(line, content));
  }
  NSAlert* alert = [[NSAlert alloc] init];
  alert.alertStyle = NSAlertStyleInformational;
  alert.messageText = base::SysUTF16ToNSString(
      l10n_util::GetStringUTF16(IDS_MAGICAN_RETIRE_DESKTOP_UNVERIFIED_TITLE));
  alert.informativeText =
      base::SysUTF16ToNSString(base::JoinString(lines, u"\n\n"));
  [alert addButtonWithTitle:l10n_util::GetNSString(IDS_APP_OK)];
  [alert runModal];
}

void ShowRestoredNotice() {
  NSAlert* alert = [[NSAlert alloc] init];
  alert.alertStyle = NSAlertStyleInformational;
  alert.messageText = base::SysUTF16ToNSString(
      l10n_util::GetStringUTF16(IDS_MAGICAN_RETIRE_DESKTOP_RESTORED_TITLE));
  alert.informativeText = base::SysUTF16ToNSString(
      l10n_util::GetStringUTF16(IDS_MAGICAN_RETIRE_DESKTOP_RESTORED));
  [alert addButtonWithTitle:l10n_util::GetNSString(IDS_APP_OK)];
  [alert runModal];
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
