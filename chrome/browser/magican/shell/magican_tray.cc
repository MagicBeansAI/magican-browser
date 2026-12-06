// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_tray.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/logging.h"
#include "base/notreached.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/grit/generated_resources.h"
#include "ui/base/l10n/l10n_util.h"

namespace magican::shell {

namespace {

std::string DictString(const base::DictValue& dict, std::string_view key) {
  const std::string* value = dict.FindString(key);
  return value ? *value : std::string();
}

const char* TrayActionToken(TrayAction action) {
  switch (action) {
    case TrayAction::kOrbToggle:
      return "orb_toggle";
    case TrayAction::kOrbTalk:
      return "orb_talk";
    case TrayAction::kOrbPause:
      return "orb_pause";
    case TrayAction::kOrbArm:
      return "orb_arm";
    case TrayAction::kScreenAsk:
      return "screen_ask";
    case TrayAction::kScreenRegion:
      return "screen_region";
    case TrayAction::kScreenClip:
      return "screen_clip";
    case TrayAction::kScreenWatch:
      return "screen_watch";
    case TrayAction::kRestartMagicianBackend:
      return "restart_magician_backend";
    case TrayAction::kStopMagicianBackend:
      return "stop_magician_backend";
    case TrayAction::kRestartSupervisor:
      return "restart_supervisor";
    case TrayAction::kStopSupervisor:
      return "stop_supervisor";
    case TrayAction::kRestartUiDevServer:
      return "restart_ui_dev_server";
    case TrayAction::kStopUiDevServer:
      return "stop_ui_dev_server";
  }
  NOTREACHED();
}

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
    case TraySlot::kServices:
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

std::vector<int> TrayMenu::CommandIdsFor(DutyId duty) const {
  for (const Duty& duty_row : duties_) {
    if (duty_row.id != duty) {
      continue;
    }
    std::vector<int> ids;
    ids.reserve(duty_row.items.size());
    for (const auto& entry : duty_row.items) {
      ids.push_back(entry.first);
    }
    return ids;
  }
  return {};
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

bool TrayMenu::SetLabel(int command_id, std::u16string label) {
  for (Duty& duty : duties_) {
    for (auto& entry : duty.items) {
      if (entry.first != command_id) {
        continue;
      }
      if (entry.second.label == label) {
        return false;
      }
      entry.second.label = std::move(label);
      return true;
    }
  }
  return false;
}

bool TrayMenu::SetEnabled(int command_id, bool enabled) {
  for (Duty& duty : duties_) {
    for (auto& [id, item] : duty.items) {
      if (id == command_id) {
        return std::exchange(item.enabled, enabled) != enabled;
      }
    }
  }
  return false;
}

bool TrayMenu::Execute(int command_id) const {
  const TrayItem* item = FindItem(command_id);
  if (!item || !item->enabled || !item->action) {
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

TrayStatusLabels TrayLabelsFromStatus(const base::DictValue& status) {
  TrayStatusLabels labels;
  const bool needs_setup = status.FindBool("needs_setup").value_or(false);
  if (needs_setup) {
    labels.status = u"Setup required";
  } else {
    const std::string health = DictString(status, "health");
    if (health.empty()) {
      labels.status = u"Magican";
    } else {
      labels.status =
          base::UTF8ToUTF16(base::StrCat({"Magican · ", health}));
    }
  }

  const bool managed = status.FindBool("runtime_managed").value_or(false);
  const std::string name = DictString(status, "runtime_name");
  // "none" is the container placement with no tool (container_runtime.cc).
  // It is not a runtime the menu should name.
  if (status.FindBool("tray_remote_engine") == true) {
    labels.runtime = u"Runtime: Remote engine";
  } else if (managed && name == "Native services") {
    labels.runtime = u"Runtime: Native services";
  } else if (managed && !name.empty() && name != "none") {
    const std::string text =
        base::StrCat({"Runtime: Container (", name, ")"});
    labels.runtime = base::UTF8ToUTF16(text);
  } else if (managed) {
    labels.runtime = u"Runtime: Container managed";
  } else if (name == "local services") {
    labels.runtime = u"Runtime: Local supervisor";
  } else {
    labels.runtime = u"Runtime: External engine";
  }
  return labels;
}

StubTrayActionHandler::~StubTrayActionHandler() = default;

bool StubTrayActionHandler::Run(TrayAction action) {
  last_ = action;
  ++run_count_;
  // Stable token only. The row does not carry a path or a command line.
  LOG(INFO) << "magican.tray." << TrayActionToken(action);
  return false;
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
