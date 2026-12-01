// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/menus_bridge.h"

#include "base/command_line.h"
#include "base/no_destructor.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/chrome_switches.h"
#include "content/public/browser/browser_thread.h"

namespace magican::menus {

namespace {

base::FilePath& RunDirectorySlot() {
  static base::NoDestructor<base::FilePath> slot;
  return *slot;
}

AutomationLink*& LinkSlot() {
  static AutomationLink* link = nullptr;
  return link;
}

}  // namespace

bool IsNativeAutomationEnabled() {
  // Depends on P1-core's first commit, which adds the switch.
  return base::CommandLine::ForCurrentProcess()->HasSwitch(
      switches::kMagicanNativeAutomation);
}

void SetRunDirectory(const base::FilePath& run_directory) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  RunDirectorySlot() = run_directory;
}

base::FilePath GetRunDirectory() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  return RunDirectorySlot();
}

void SetAutomationLink(AutomationLink* link) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  LinkSlot() = link;
}

AutomationLink* GetAutomationLink() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  return LinkSlot();
}

bool IsAutomationProfile(content::BrowserContext* context) {
  AutomationLink* link = GetAutomationLink();
  if (!link || !context) {
    return false;
  }
  Profile* automation_profile = link->GetAutomationProfile();
  return automation_profile &&
         Profile::FromBrowserContext(context) == automation_profile;
}

}  // namespace magican::menus
