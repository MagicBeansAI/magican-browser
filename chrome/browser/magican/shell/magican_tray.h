// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_TRAY_H_
#define CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_TRAY_H_

#include <optional>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/types/id_type.h"
#include "base/values.h"
#include "ui/base/accelerators/accelerator.h"

// Magican: the pure parts of the menu-bar item: the composition of its menu
// from each lane's items, and the pending-approval count it shows. Design:
// plans/work/out/design-C2-p2-06.md §2 ("Tray").
namespace magican::shell {

// Where an item sits in the menu. The order is Desktop's tray menu
// (desktop/src-tauri/src/tray.rs:384-407); the comments name the Desktop items
// each slot is for. Items in the same slot keep the order they were added in.
enum class TraySlot {
  // Group 1: state.
  kStatus,   // Status label.
  kRuntime,  // Runtime label.
  // Group 2: surfaces.
  kQuickAutomate,  // Quick Automate…
  kOrb,            // Ambient Orb ▸
  kScreen,         // Screen ▸
  kOpenApp,        // Open App
  // Group 3: the local runtime.
  kRuntimeControls,  // Start, Stop, Restart.
  kServices,         // Services ▸
  // Group 4: settings and logs.
  kSettings,  // Settings…
  kLogs,      // View Logs…
  // Group 5: updates.
  kUpdates,  // Check for Updates…
  // Group 6: the app itself.
  kApp,  // Restart Magican, Quit Magican.
};

// The menu group `slot` belongs to; a separator falls between groups.
int TraySlotGroup(TraySlot slot);

// One item of the menu-bar item's menu.
struct TrayItem {
  TrayItem(TraySlot slot, std::u16string label, base::RepeatingClosure action);
  TrayItem(const TrayItem&);
  TrayItem& operator=(const TrayItem&);
  TrayItem(TrayItem&&);
  TrayItem& operator=(TrayItem&&);
  ~TrayItem();

  TraySlot slot;
  std::u16string label;
  // Run on the UI thread when the item is chosen.
  base::RepeatingClosure action;
  // Shown next to the label, and a key equivalent while the menu is open.
  std::optional<ui::Accelerator> accelerator;
  // Status rows are disabled. Every other item starts enabled, so a menu
  // built before this flag existed stays clickable.
  bool enabled = true;
};

// A row of the composed menu that is a separator, not an item.
inline constexpr int kTraySeparator = 0;

// Reserve one positive command id per slot for native submenu headers.
// Action ids start after the last slot so a header cannot dispatch an action.
constexpr int TraySubmenuCommandId(TraySlot slot) {
  return kTraySeparator + 1 + static_cast<int>(slot);
}
inline constexpr int kFirstTrayActionCommandId =
    TraySubmenuCommandId(TraySlot::kApp) + 1;

// The menu-bar item's menu, composed from duties. A duty is one lane's set of
// items (for example P2-02's runtime items); its items are shown only while
// the browser owns that duty, so Desktop's tray keeps the items it still
// serves. The menu shows the owned duties' items in TraySlot order, with a
// separator between groups and none at either end.
class TrayMenu {
 public:
  using DutyId = base::IdType32<class TrayDutyTag>;

  TrayMenu();
  TrayMenu(const TrayMenu&) = delete;
  TrayMenu& operator=(const TrayMenu&) = delete;
  ~TrayMenu();

  // Adds a duty with `items`, not yet owned (hidden). Each item gets a command
  // id, positive and unique for this menu's lifetime.
  DutyId AddDuty(std::vector<TrayItem> items);
  // Removes the duty and its items. No-op for an unknown id.
  void RemoveDuty(DutyId duty);
  // Shows (owned) or hides the duty's items. Returns whether the menu changed.
  bool SetOwned(DutyId duty, bool owned);
  // Command ids of `duty`, in add order. Empty when `duty` is unknown.
  std::vector<int> CommandIdsFor(DutyId duty) const;

  // The menu's rows: item command ids, and kTraySeparator for separators.
  std::vector<int> Layout() const;
  // The shown item with `command_id`, or null.
  const TrayItem* FindItem(int command_id) const;
  // Rewrites the label of `command_id` in any duty, hidden or shown.
  // False when the id is unknown or the text is unchanged.
  bool SetLabel(int command_id, std::u16string label);
  bool SetEnabled(int command_id, bool enabled);
  // Runs the action of a shown, enabled item. The action may change the menu.
  bool Execute(int command_id) const;

 private:
  struct Duty;

  std::vector<Duty> duties_;
  DutyId::Generator duty_ids_;
  int next_command_id_ = kFirstTrayActionCommandId;
};

// The largest count shown as a number; a larger count shows as "999+".
inline constexpr int kMaxShownPendingApprovals = 999;

// The text next to the menu-bar icon for `count` pending approvals: empty for
// zero (or less), else the number, as Desktop's update_tray_icon_count
// (tray.rs:700-726).
std::u16string PendingApprovalTitle(int count);

// The menu-bar item's tooltip, which VoiceOver reads as its help:
// "Magican", plus the pending approvals when there are any.
std::u16string TrayToolTip(int count);

// The status and runtime rows, from a get_status dict. Missing fields
// fail closed. "Native services" matches runtime_paths.h
// kNativeRuntimeName; this target does not depend on the runtime.
struct TrayStatusLabels {
  std::u16string status;
  std::u16string runtime;
};
TrayStatusLabels TrayLabelsFromStatus(const base::DictValue& status);

// Native Orb, screen and service actions dispatched by the shell.
enum class TrayAction {
  kOrbToggle,
  kOrbTalk,
  kOrbPause,
  kOrbArm,
  kScreenAsk,
  kScreenRegion,
  kScreenClip,
  kScreenWatch,
  kRestartMagicianBackend,
  kStopMagicianBackend,
  kRestartSupervisor,
  kStopSupervisor,
  kRestartUiDevServer,
  kStopUiDevServer,
};

class TrayActionHandler {
 public:
  virtual ~TrayActionHandler() = default;
  // False: the action was not performed.
  virtual bool Run(TrayAction action) = 0;
};

class StubTrayActionHandler : public TrayActionHandler {
 public:
  StubTrayActionHandler() = default;
  ~StubTrayActionHandler() override;

  bool Run(TrayAction action) override;

  std::optional<TrayAction> last() const { return last_; }
  int run_count() const { return run_count_; }

 private:
  std::optional<TrayAction> last_;
  int run_count_ = 0;
};

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_TRAY_H_
