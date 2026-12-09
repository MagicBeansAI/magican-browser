// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/common/automation_link.h"

#include "base/feature_list.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/magican_features.h"
#include "content/public/browser/browser_thread.h"

namespace magican {

namespace {

AutomationLink*& LinkSlot() {
  static AutomationLink* link = nullptr;
  return link;
}

bool& NeedsSignedBuildSlot() {
  static bool needs_signed_build = false;
  return needs_signed_build;
}

}  // namespace

bool AutomationLink::HasVerifiedControlConnection() const {
  return false;
}

bool AutomationLink::OwnsTab(content::WebContents& contents) const {
  return false;
}

bool IsNativeAutomationEnabled() {
  return base::FeatureList::IsEnabled(
      chrome::features::kMagicanNativeAutomation);
}

void SetAutomationLink(AutomationLink* link) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  LinkSlot() = link;
}

AutomationLink* GetAutomationLink() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  return LinkSlot();
}

void SetAutomationNeedsSignedBuild(bool needs_signed_build) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  NeedsSignedBuildSlot() = needs_signed_build;
}

bool AutomationNeedsSignedBuild() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  return NeedsSignedBuildSlot();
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

}  // namespace magican
