// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_DESKTOP_RETIRE_RETIRE_MAC_H_
#define CHROME_BROWSER_MAGICAN_DESKTOP_RETIRE_RETIRE_MAC_H_

#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "chrome/browser/magican/desktop_retire/retire_plan.h"
#include "chrome/browser/magican/desktop_retire/retire_runner.h"
#include "chrome/browser/magican/runtime/launch_agent_mac.h"

// AppKit, LaunchServices and ServiceManagement for Desktop's retirement.
namespace magican::desktop_retire {

// UI thread: LaunchServices' copies of kDesktopBundleId and the running
// instances (by bundle ID, or by a Desktop executable name for an
// unbundled build), never this process.
BundleProbe ProbeDesktopApps();

// The real seam. Any thread: NSRunningApplication and NSFileManager are
// thread safe, and the Info.plist read goes around NSBundle's cache.
class MacRetireOs : public RetireOs {
 public:
  MacRetireOs();
  ~MacRetireOs() override;

  std::optional<std::string> BundleIdentifier(
      const base::FilePath& bundle) override;
  bool IsSignedDesktop(const base::FilePath& bundle) override;
  bool IsSignedDesktopProcess(pid_t pid) override;
  bool DesktopRunning() override;
  bool QuitDesktop() override;
  std::optional<base::FilePath> MoveToTrash(
      const base::FilePath& bundle) override;
  bool PutBack(const TrashedBundle& bundle) override;
  bool RegisterLoginItem() override;
  bool UnregisterLoginItem() override;
  runtime::LaunchctlRunner& Launchctl() override;
  uid_t Uid() override;

 private:
  runtime::SystemLaunchctlRunner launchctl_;
};

// UI thread: the app-modal consent dialog, its strings localized
// (IDS_MAGICAN_RETIRE_DESKTOP_*). True for Replace; Escape declines.
bool ShowConsentDialog(const ConsentContent& content);

// UI thread: names copies with Desktop's ID that Magic Beans did not sign
// (UnverifiedNoticeFor), localized.
void ShowUnverifiedNotice(const ConsentContent& content);

// UI thread: after a complete rollback, how the old app starts again.
void ShowRestoredNotice();

// UI thread: what did not work, once.
void ShowRetireNotice(const std::string& title,
                      const std::vector<std::string>& lines);

}  // namespace magican::desktop_retire

#endif  // CHROME_BROWSER_MAGICAN_DESKTOP_RETIRE_RETIRE_MAC_H_
