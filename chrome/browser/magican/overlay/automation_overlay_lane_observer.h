// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OVERLAY_AUTOMATION_OVERLAY_LANE_OBSERVER_H_
#define CHROME_BROWSER_MAGICAN_OVERLAY_AUTOMATION_OVERLAY_LANE_OBSERVER_H_

#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "base/memory/raw_ref.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/magican/automation/lane_observers.h"
#include "chrome/browser/magican/overlay/automation_overlay_controller.h"

namespace magican::automation {
class LaneRegistry;
}

namespace magican {

class AutomationOverlayLaneObserver final
    : public automation::LaneStatusObserver,
      public automation::LaneCommandObserver {
 public:
  explicit AutomationOverlayLaneObserver(automation::LaneRegistry& registry);
  ~AutomationOverlayLaneObserver() override;

 private:
  struct PendingCommand {
    int64_t id;
    int generation;
    AutomationOverlayController::CommandContext context;
    mojom::OverlayAction action;
  };

  void OnLaneStatusChanged(const automation::LaneStatus& status) override;
  void OnLaneStatusCleared(const std::string& lane) override;
  void OnLaneConnectionsChanged(const std::string& lane, int live) override;
  void OnTabLaneChanged(automation::TabKey tab,
                        const std::optional<std::string>& lane) override;
  void OnLaneCommandWillDispatch(
      const automation::LaneCommand& command) override;
  void OnLaneCommandCompleted(const automation::LaneCommand& command,
                              const std::optional<std::string>& error) override;

  void UpdateTab(automation::TabKey tab, const automation::LaneStatus& status);
  void ClearTab(automation::TabKey tab);

  const raw_ref<automation::LaneRegistry> registry_;
  std::map<automation::TabKey, base::WeakPtr<content::WebContents>>
      displayed_tabs_;
  std::map<automation::TabKey, PendingCommand> pending_commands_;
};

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_OVERLAY_AUTOMATION_OVERLAY_LANE_OBSERVER_H_
