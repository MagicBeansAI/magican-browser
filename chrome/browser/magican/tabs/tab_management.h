// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_TABS_TAB_MANAGEMENT_H_
#define CHROME_BROWSER_MAGICAN_TABS_TAB_MANAGEMENT_H_

#include <map>
#include <memory>

#include "base/functional/callback.h"
#include "chrome/browser/magican/automation/automation_session.h"

class Profile;

namespace content {
class WebContents;
}

namespace magican::tabs_ui {

// UI thread. The native protection owner returns true only when its
// authoritative quarantine and secure-fill state confirms eligibility.
void SetTabManagementEligibilityResolver(
    base::RepeatingCallback<bool(const content::WebContents&)> resolver);

// Owned by the native automation host on the UI thread. Snapshot handles
// are scoped to the control connection and chat turn that requested them.
class TabManagement {
 public:
  TabManagement();
  ~TabManagement();

  void HandleRequest(automation::AutomationSession* session,
                     Profile* profile,
                     automation::BrowserLevelAction action,
                     const base::DictValue& params,
                     automation::AutomationHost::ControlReply reply);
  void ForgetSession(automation::AutomationSession* session);

 private:
  struct Snapshot;

  std::map<automation::AutomationSession*, std::unique_ptr<Snapshot>>
      snapshots_;
};

}  // namespace magican::tabs_ui

#endif  // CHROME_BROWSER_MAGICAN_TABS_TAB_MANAGEMENT_H_
