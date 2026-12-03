// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_TABS_TAB_MANAGEMENT_H_
#define CHROME_BROWSER_MAGICAN_TABS_TAB_MANAGEMENT_H_

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/magican/automation/automation_session.h"

class Profile;

namespace content {
class WebContents;
}

namespace magican::tabs_ui {

class TabManagementClose;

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
  void ForgetContents(const content::WebContents* contents);

 private:
  friend class TabManagementBrowserTest;

  struct Snapshot;

  void StartClose(automation::AutomationSession* session,
                  scoped_refptr<Snapshot> snapshot,
                  const base::DictValue& params,
                  automation::AutomationHost::ControlReply reply);
  void OnCloseFinished(automation::AutomationHost::ControlReply reply,
                       base::DictValue result);
  // One snapshot per chat turn on this connection. A later turn's list does
  // not replace an earlier turn's snapshot.
  void RememberSnapshot(automation::AutomationSession* session,
                        scoped_refptr<Snapshot> snapshot);

  // `raw_ptr` so this key passes the Chromium raw-pointer field check.
  // Ordering uses the session address, then the turn id.
  struct SnapshotKey {
    raw_ptr<automation::AutomationSession> session;
    std::string request_id;
  };
  struct SnapshotKeyLess {
    bool operator()(const SnapshotKey& left, const SnapshotKey& right) const {
      const auto less = std::less<automation::AutomationSession*>{};
      automation::AutomationSession* const left_session = left.session.get();
      automation::AutomationSession* const right_session = right.session.get();
      if (less(left_session, right_session)) {
        return true;
      }
      if (less(right_session, left_session)) {
        return false;
      }
      return left.request_id < right.request_id;
    }
  };

  std::map<SnapshotKey, scoped_refptr<Snapshot>, SnapshotKeyLess> snapshots_;
  std::set<std::string> consumed_intents_;
  raw_ptr<automation::AutomationSession> close_session_ = nullptr;
  std::string close_request_id_;
  std::unique_ptr<TabManagementClose> pending_close_;
  base::WeakPtrFactory<TabManagement> weak_factory_{this};
};

}  // namespace magican::tabs_ui

#endif  // CHROME_BROWSER_MAGICAN_TABS_TAB_MANAGEMENT_H_
