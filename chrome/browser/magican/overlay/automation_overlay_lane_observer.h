// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OVERLAY_AUTOMATION_OVERLAY_LANE_OBSERVER_H_
#define CHROME_BROWSER_MAGICAN_OVERLAY_AUTOMATION_OVERLAY_LANE_OBSERVER_H_

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ref.h"
#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/automation/lane_observers.h"
#include "chrome/browser/magican/overlay/automation_overlay_controller.h"
#include "chrome/browser/magican/wheel/wheel_state.h"

namespace magican::automation {
class LaneRegistry;
}

namespace magican {

class AutomationOverlayLaneObserver final
    : public automation::LaneStatusObserver,
      public automation::LaneCommandObserver {
 public:
  using ControlRequestHandler =
      base::RepeatingCallback<bool(automation::TabKey tab,
                                   std::string_view lane,
                                   std::string_view execution_id,
                                   automation::ExecutionControlAction action)>;

  explicit AutomationOverlayLaneObserver(
      automation::LaneRegistry& registry,
      ControlRequestHandler request_control = {});
  ~AutomationOverlayLaneObserver() override;

  void SetControlConnectionAvailable(bool available);

 private:
  struct DisplayedTab {
    base::WeakPtr<content::WebContents> contents;
    base::CallbackListSubscription will_discard;
  };

  struct PendingCommand {
    int64_t id;
    int generation;
    AutomationOverlayController::CommandContext context;
    mojom::OverlayAction action;
  };

  void OnLaneStatusChanged(const automation::LaneStatus& status) override;
  void OnLaneStatusCleared(const std::string& lane) override;
  void OnLaneRevoked(const std::string& lane) override;
  void OnLaneConnectionsChanged(const std::string& lane, int live) override;
  void OnTabLaneChanged(automation::TabKey tab,
                        const std::optional<std::string>& lane) override;
  void OnLaneCommandWillDispatch(
      const automation::LaneCommand& command) override;
  void OnLaneCommandCompleted(const automation::LaneCommand& command,
                              const std::optional<std::string>& error) override;

  void WatchTabWheel(automation::TabKey tab);
  void OnWheelChanged(automation::TabKey tab, wheel::WheelSnapshot snapshot);
  void RefreshTab(automation::TabKey tab);
  void UpdateTab(automation::TabKey tab,
                 const std::string& lane,
                 const automation::LaneStatus* status,
                 wheel::WheelSnapshot snapshot);
  void UpdateControls(automation::TabKey tab,
                      content::WebContents* contents,
                      const automation::LaneStatus* status,
                      wheel::WheelSnapshot snapshot);
  void RefreshLaneControls(const std::string& lane);
  void RequestControl(automation::TabKey tab,
                      const std::string& lane,
                      const std::string& execution_id,
                      wheel::WheelSnapshot presented_wheel,
                      automation::ExecutionControlAction action);
  void ClearPendingControl(const std::string& lane);
  void ClearLaneDisplay(const std::string& lane);
  void ClearTab(automation::TabKey tab);
  const raw_ref<automation::LaneRegistry> registry_;
  std::map<automation::TabKey, DisplayedTab> displayed_tabs_;
  std::map<automation::TabKey, std::unique_ptr<wheel::WheelStateObservation>>
      wheel_observations_;
  std::map<automation::TabKey, PendingCommand> pending_commands_;
  // Genuine status pushes acknowledge requests. Other display updates only
  // re-read this state. A lane has at most one request in flight.
  std::map<std::string, std::unique_ptr<base::OneShotTimer>> pending_controls_;
  // The registry retains status until closeLane, even when authority ends.
  std::set<std::string> revoked_statuses_;
  ControlRequestHandler request_control_;
  bool control_connection_available_ = false;
  base::WeakPtrFactory<AutomationOverlayLaneObserver> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_OVERLAY_AUTOMATION_OVERLAY_LANE_OBSERVER_H_
