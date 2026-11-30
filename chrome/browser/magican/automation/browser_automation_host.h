// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_BROWSER_AUTOMATION_HOST_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_BROWSER_AUTOMATION_HOST_H_

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/memory/weak_ptr.h"
#include "chrome/browser/magican/automation/automation_session.h"
#include "chrome/browser/magican/automation/lane_registry.h"

namespace content {
class WebContents;
}  // namespace content

namespace magican::automation {

// AutomationHost backed by the real browser: tabs come from the DevTools
// agent hosts of regular-profile tabs, new tabs open through Navigate(), and
// owned tabs are watched for popups (O3) and destruction (O7). UI thread.
class BrowserAutomationHost : public AutomationHost {
 public:
  BrowserAutomationHost();
  BrowserAutomationHost(const BrowserAutomationHost&) = delete;
  BrowserAutomationHost& operator=(const BrowserAutomationHost&) = delete;
  ~BrowserAutomationHost() override;

  // AutomationHost:
  LaneRegistry& registry() override;
  std::string BrowserProduct() override;
  std::vector<TabTarget> ListTabs() override;
  std::optional<TabTarget> FindTarget(std::string_view target_id) override;
  std::optional<TabTarget> CreateTab(const std::string& url,
                                     bool background) override;
  bool CloseTab(TabKey tab) override;
  std::unique_ptr<TabChannel> Attach(const TabTarget& target,
                                     TabChannelClient* client) override;

 private:
  class TabWatcher;
  class PendingPopupWatcher;

  // The target for `contents` if the restricted client may see it.
  std::optional<TabTarget> TargetFor(content::WebContents* contents);
  void Watch(TabKey tab, content::WebContents* contents);
  void OnPopupOpened(TabKey opener, content::WebContents* popup);
  // Claims a popup that was opened before it had a tab, once it has one.
  void TryClaimPendingPopup(content::WebContents* popup);
  void ForgetPendingPopup(content::WebContents* popup);
  std::vector<std::unique_ptr<PendingPopupWatcher>>::iterator FindPendingPopup(
      content::WebContents* popup);
  void OnContentsDestroyed(TabKey tab);
  void CheckTabAfterContentsDestroyed(TabKey tab);

  LaneRegistry registry_;
  std::map<TabKey, std::unique_ptr<TabWatcher>> watchers_;
  // Popups from owned tabs not yet in a tab strip; each knows its opener.
  std::vector<std::unique_ptr<PendingPopupWatcher>> pending_popups_;
  base::WeakPtrFactory<BrowserAutomationHost> weak_factory_{this};
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_BROWSER_AUTOMATION_HOST_H_
