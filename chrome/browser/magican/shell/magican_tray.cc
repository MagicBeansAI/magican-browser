// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_tray.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/notreached.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "chrome/grit/generated_resources.h"
#include "ui/base/l10n/l10n_util.h"

namespace magican::shell {

namespace {


}  // namespace

int TraySlotGroup(TraySlot slot) {
  switch (slot) {
    case TraySlot::kStatus:
    case TraySlot::kRuntime:
      return 1;
    case TraySlot::kQuickAutomate:
    case TraySlot::kOrb:
    case TraySlot::kScreen:
    case TraySlot::kOpenApp:
      return 2;
    case TraySlot::kRuntimeControls:
      return 3;
    case TraySlot::kSettings:
    case TraySlot::kLogs:
      return 4;
    case TraySlot::kUpdates:
      return 5;
    case TraySlot::kApp:
      return 6;
  }
  NOTREACHED();
}

TrayItem::TrayItem(TraySlot slot,
                   std::u16string label,
                   base::RepeatingClosure action)
    : slot(slot), label(std::move(label)), action(std::move(action)) {}
TrayItem::TrayItem(const TrayItem&) = default;
TrayItem& TrayItem::operator=(const TrayItem&) = default;
TrayItem::TrayItem(TrayItem&&) = default;
TrayItem& TrayItem::operator=(TrayItem&&) = default;
TrayItem::~TrayItem() = default;

struct TrayMenu::Duty {
  DutyId id;
  bool owned = false;
  // Each item with its command id, in the order added.
  std::vector<std::pair<int, TrayItem>> items;
};

TrayMenu::TrayMenu() = default;
TrayMenu::~TrayMenu() = default;

TrayMenu::DutyId TrayMenu::AddDuty(std::vector<TrayItem> items) {
  Duty duty;
  duty.id = duty_ids_.GenerateNextId();
  for (TrayItem& item : items) {
    duty.items.emplace_back(next_command_id_++, std::move(item));
  }
  duties_.push_back(std::move(duty));
  return duties_.back().id;
}

void TrayMenu::RemoveDuty(DutyId duty) {
  std::erase_if(duties_, [duty](const Duty& d) { return d.id == duty; });
}

bool TrayMenu::SetOwned(DutyId duty, bool owned) {
  for (Duty& d : duties_) {
    if (d.id == duty) {
      if (d.owned == owned) {
        return false;
      }
      d.owned = owned;
      return !d.items.empty();
    }
  }
  return false;
}

std::vector<int> TrayMenu::Layout() const {
  struct Shown {
    TraySlot slot;
    int command_id;
  };
  std::vector<Shown> shown;
  for (const Duty& duty : duties_) {
    if (!duty.owned) {
      continue;
    }
    for (const auto& [command_id, item] : duty.items) {
      shown.push_back({item.slot, command_id});
    }
  }
  // Command ids grow in the order items were added, so within a slot they
  // keep that order.
  std::ranges::sort(shown, [](const Shown& a, const Shown& b) {
    return a.slot != b.slot ? a.slot < b.slot : a.command_id < b.command_id;
  });

  std::vector<int> layout;
  std::optional<int> group;
  for (const Shown& item : shown) {
    const int item_group = TraySlotGroup(item.slot);
    if (group && *group != item_group) {
      layout.push_back(kTraySeparator);
    }
    group = item_group;
    layout.push_back(item.command_id);
  }
  return layout;
}

const TrayItem* TrayMenu::FindItem(int command_id) const {
  for (const Duty& duty : duties_) {
    if (!duty.owned) {
      continue;
    }
    for (const auto& [id, item] : duty.items) {
      if (id == command_id) {
        return &item;
      }
    }
  }
  return nullptr;
}

bool TrayMenu::Execute(int command_id) const {
  const TrayItem* item = FindItem(command_id);
  if (!item) {
    return false;
  }
  // Copied first: the action may remove its own duty.
  const base::RepeatingClosure action = item->action;
  if (action) {
    action.Run();
  }
  return true;
}

std::u16string PendingApprovalTitle(int count) {
  if (count <= 0) {
    return std::u16string();
  }
  if (count > kMaxShownPendingApprovals) {
    return base::StrCat(
        {base::NumberToString16(kMaxShownPendingApprovals), u"+"});
  }
  return base::NumberToString16(count);
}

std::u16string TrayToolTip(int count) {
  if (count <= 0) {
    return l10n_util::GetStringUTF16(IDS_MAGICAN_TRAY_TOOLTIP);
  }
  if (count == 1) {
    return l10n_util::GetStringUTF16(IDS_MAGICAN_TRAY_TOOLTIP_PENDING_ONE);
  }
  return l10n_util::GetStringFUTF16(IDS_MAGICAN_TRAY_TOOLTIP_PENDING_MANY,
                                    PendingApprovalTitle(count));
}

}  // namespace magican::shell
