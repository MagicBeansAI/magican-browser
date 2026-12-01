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

#include "base/files/file_path.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "chrome/browser/magican/automation/automation_session.h"
#include "chrome/browser/magican/automation/lane_registry.h"
#include "chrome/browser/magican/menus/menus_bridge.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_observer.h"

class GURL;

namespace content {
class WebContents;
}  // namespace content

namespace tabs {
class TabInterface;
}  // namespace tabs

namespace magican::automation {

// AutomationHost backed by the real browser: tabs come from the DevTools
// agent hosts of regular-profile tabs, new tabs open through Navigate(), and
// owned tabs are watched for popups (O3) and destruction (O7). UI thread.
class BrowserAutomationHost : public AutomationHost,
                              public ProfileObserver,
                              public magican::menus::AutomationLink {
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
  bool ContextualAssistAvailable() override;
  void ProbeContextualAssist(ControlReply reply) override;
  void CaptureContextualAssistTab(std::optional<int> tab_id,
                                  ControlReply reply) override;
  void OnControlSessionOpened(AutomationSession* session) override;
  void OnControlSessionClosed(AutomationSession* session) override;

  // magican::menus::AutomationLink:
  bool SendControlEvent(std::string_view method,
                        const base::DictValue& params) override;
  Profile* GetAutomationProfile() override;

  // ProfileObserver:
  void OnProfileWillBeDestroyed(Profile* profile) override;

 private:
  class TabWatcher;
  class PendingPopupWatcher;

  // The one profile automation works in: the original profile of the
  // startup (last used) profile, chosen once when the host is created, or on
  // first use if none was loaded then. It is pinned by path, so when macOS
  // unloads it on last-window close and the user reopens it, the reloaded
  // profile is the automation profile again; no other profile ever is. The
  // extension lived in a single profile (debugger_api.cc:181-192); tabs of
  // every other profile are invisible. Null while the profile is unloaded.
  Profile* AutomationProfile();
  // `contents`' tab if it is a regular tab of the automation profile.
  tabs::TabInterface* AutomatableTab(content::WebContents* contents);

  // The target for `contents` if the restricted client may see it.
  std::optional<TabTarget> TargetFor(content::WebContents* contents);
  void Watch(TabKey tab, content::WebContents* contents);
  void OnPopupOpened(TabKey opener, content::WebContents* popup);
  // Claims a popup that was opened before it had a tab, once it has one.
  void TryClaimPendingPopup(content::WebContents* popup);
  void ForgetPendingPopup(content::WebContents* popup);
  std::vector<std::unique_ptr<PendingPopupWatcher>>::iterator FindPendingPopup(
      content::WebContents* popup);
  // Cookie scope B2: a frame of `tab` committed `url`; an owned tab adds its
  // site to the lane.
  void OnNavigationCommitted(TabKey tab, const GURL& url);
  // Adds the sites every frame of `contents` shows now, for a tab that joins
  // a lane after its first commits (a claimed popup).
  void RecordCurrentSites(TabKey tab, content::WebContents* contents);
  void OnContentsDestroyed(TabKey tab);
  void CheckTabAfterContentsDestroyed(TabKey tab);

  LaneRegistry registry_;
  raw_ptr<Profile> profile_ = nullptr;
  base::FilePath profile_path_;
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{this};
  std::map<TabKey, std::unique_ptr<TabWatcher>> watchers_;
  // Popups from owned tabs not yet in a tab strip; each knows its opener.
  std::vector<std::unique_ptr<PendingPopupWatcher>> pending_popups_;
  // Magician control connections that said hello, in order.
  std::vector<raw_ptr<AutomationSession>> control_sessions_;
  base::WeakPtrFactory<BrowserAutomationHost> weak_factory_{this};
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_BROWSER_AUTOMATION_HOST_H_
