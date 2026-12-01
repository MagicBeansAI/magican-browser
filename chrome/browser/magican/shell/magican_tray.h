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
};

// A row of the composed menu that is a separator, not an item.
inline constexpr int kTraySeparator = 0;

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

  // The menu's rows: item command ids, and kTraySeparator for separators.
  std::vector<int> Layout() const;
  // The shown item with `command_id`, or null.
  const TrayItem* FindItem(int command_id) const;
  // Runs the action of the shown item with `command_id`. Returns false when
  // no shown item has that id. The action may change this menu.
  bool Execute(int command_id) const;

 private:
  struct Duty;

  std::vector<Duty> duties_;
  DutyId::Generator duty_ids_;
  int next_command_id_ = kTraySeparator + 1;
};

// The largest count shown as a number; a larger count shows as "999+".
inline constexpr int kMaxShownPendingApprovals = 999;

// The text next to the menu-bar icon for `count` pending approvals: empty for
// zero (or less), else the number, as Desktop's update_tray_icon_count
// (tray.rs:700-726).
std::u16string PendingApprovalTitle(int count);

// The menu-bar item's tooltip, which VoiceOver reads as its help:
// "Magican Browser", plus the pending approvals when there are any.
std::u16string TrayToolTip(int count);

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_TRAY_H_
