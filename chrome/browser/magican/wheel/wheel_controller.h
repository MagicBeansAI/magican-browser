// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_CONTROLLER_H_
#define CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_CONTROLLER_H_

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>

#include "base/memory/raw_ref.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/magican/automation/lane_observers.h"
#include "chrome/browser/magican/wheel/wheel_state.h"

namespace magican::automation {
class LaneRegistry;
}

namespace magican::wheel {

// The native automation host's UI-sequence publisher. The registry owns
// tab and run admission. The host reports the lifetime of the admitted tab
// handle and its current primary document. A notification can run inside a
// registry or tab-model update; callbacks can read and observe synchronously.
class WheelController final : public WheelStateProvider,
                              private automation::LaneStatusObserver {
 public:
  explicit WheelController(automation::LaneRegistry& registry);
  ~WheelController() override;

  WheelController(const WheelController&) = delete;
  WheelController& operator=(const WheelController&) = delete;

  void TabAvailable(automation::TabKey tab);
  void TabDocumentChanged(automation::TabKey tab);
  void TabClosed(automation::TabKey tab);
  void ClearTabs();

  // Called synchronously for a genuine activating input on the current tab.
  // The local hold lasts for the owned run, including across page changes.
  void TakeWheelOnUserInput(automation::TabKey tab);
  // An agent can mutate only while the current owned tab has this revision.
  std::optional<uint64_t> AgentRevision(automation::TabKey tab) const;

  base::CallbackListSubscription WatchWheel(automation::TabKey tab,
                                            WheelChanged callback) override;

 private:
  struct Entry;
  struct Update {
    scoped_refptr<Entry> entry;
    WheelSnapshot snapshot;
  };
  struct Run {
    Run();
    ~Run();

    void RetireExecution();

    uint64_t epoch = 0;
    std::optional<std::string> execution_id;
    std::set<std::string> retired_executions;
    bool paused = false;
    bool terminal = false;
  };

  // automation::LaneStatusObserver:
  void OnLaneStatusChanged(const automation::LaneStatus& status) override;
  void OnLaneRevoked(const std::string& lane) override;
  void OnLaneRunOpened(const std::string& lane) override;
  void OnLaneRunEnded(const std::string& lane) override;
  void OnTabControlChanged(automation::TabKey tab) override;
  void OnTabLaneChanged(automation::TabKey tab,
                        const std::optional<std::string>& lane) override;

  scoped_refptr<Entry> GetOrCreateEntry(automation::TabKey tab);
  void PruneTab(automation::TabKey tab);
  void RefreshLane(const std::string& lane, bool invalidate_revision = false);
  void RefreshTab(automation::TabKey tab, bool invalidate_revision = false);
  void NotifyUpdates();

  const raw_ref<automation::LaneRegistry> registry_;
  std::map<std::string, Run> runs_;
  std::map<automation::TabKey, scoped_refptr<Entry>> tabs_;
  std::deque<Update> updates_;
  bool notifying_ = false;
  uint64_t run_epoch_ = 0;
  uint64_t revision_ = 0;
  base::WeakPtrFactory<WheelController> weak_factory_{this};
};

}  // namespace magican::wheel

#endif  // CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_CONTROLLER_H_
