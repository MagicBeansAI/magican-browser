// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_tray.h"

#include <string>
#include <utility>
#include <vector>

#include "base/functional/callback_helpers.h"
#include "base/test/bind.h"
#include "base/values.h"
#include "testing/gmock/include/gmock/gmock.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::shell {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;

TrayItem Item(TraySlot slot, std::u16string label) {
  return TrayItem(slot, std::move(label), base::DoNothing());
}

// The labels of the menu's rows, with "-" for a separator.
std::vector<std::u16string> Labels(const TrayMenu& menu) {
  std::vector<std::u16string> labels;
  for (int command_id : menu.Layout()) {
    if (command_id == kTraySeparator) {
      labels.push_back(u"-");
      continue;
    }
    const TrayItem* item = menu.FindItem(command_id);
    labels.push_back(item ? item->label : u"?");
  }
  return labels;
}

TEST(MagicanTrayTest, SlotGroupsFollowDesktopSeparators) {
  // tray.rs:384-407: separators after Runtime, Open App, the runtime
  // controls, View Logs and the updates group.
  EXPECT_EQ(TraySlotGroup(TraySlot::kStatus),
            TraySlotGroup(TraySlot::kRuntime));
  EXPECT_EQ(TraySlotGroup(TraySlot::kQuickAutomate),
            TraySlotGroup(TraySlot::kOpenApp));
  EXPECT_EQ(TraySlotGroup(TraySlot::kSettings), TraySlotGroup(TraySlot::kLogs));
  EXPECT_LT(TraySlotGroup(TraySlot::kRuntime),
            TraySlotGroup(TraySlot::kQuickAutomate));
  EXPECT_LT(TraySlotGroup(TraySlot::kOpenApp),
            TraySlotGroup(TraySlot::kRuntimeControls));
  EXPECT_LT(TraySlotGroup(TraySlot::kRuntimeControls),
            TraySlotGroup(TraySlot::kSettings));
  EXPECT_LT(TraySlotGroup(TraySlot::kLogs), TraySlotGroup(TraySlot::kUpdates));
  EXPECT_LT(TraySlotGroup(TraySlot::kUpdates), TraySlotGroup(TraySlot::kApp));
}

TEST(MagicanTrayTest, EmptyMenu) {
  TrayMenu menu;
  EXPECT_THAT(menu.Layout(), IsEmpty());
  EXPECT_EQ(nullptr, menu.FindItem(1));
  EXPECT_FALSE(menu.Execute(1));
}

TEST(MagicanTrayTest, DutyIsHiddenUntilOwned) {
  TrayMenu menu;
  const TrayMenu::DutyId app =
      menu.AddDuty({Item(TraySlot::kApp, u"Restart Magican"),
                    Item(TraySlot::kApp, u"Quit Magican")});
  EXPECT_THAT(menu.Layout(), IsEmpty());

  EXPECT_TRUE(menu.SetOwned(app, true));
  EXPECT_THAT(Labels(menu), ElementsAre(u"Restart Magican", u"Quit Magican"));
  EXPECT_FALSE(menu.SetOwned(app, true));

  EXPECT_TRUE(menu.SetOwned(app, false));
  EXPECT_THAT(menu.Layout(), IsEmpty());
  EXPECT_FALSE(menu.SetOwned(app, false));
}

TEST(MagicanTrayTest, TodaysMenu) {
  // The shell's own items. Start() also owns a surface duty (status,
  // runtime, orb, screen, controls, settings, updates) which this menu
  // does not build. Tauri put Orb and Screen in submenus; the slots stay
  // flat.
  TrayMenu menu;
  menu.SetOwned(menu.AddDuty({Item(TraySlot::kApp, u"Restart Magican"),
                              Item(TraySlot::kApp, u"Quit Magican")}),
                true);
  menu.SetOwned(
      menu.AddDuty({Item(TraySlot::kQuickAutomate, u"Quick Automate…"),
                    Item(TraySlot::kOpenApp, u"Open App"),
                    Item(TraySlot::kLogs, u"View Logs…")}),
      true);
  // View Logs… sits in Desktop's settings-and-logs group, between separators.
  EXPECT_THAT(Labels(menu),
              ElementsAre(u"Quick Automate…", u"Open App", u"-", u"View Logs…",
                          u"-", u"Restart Magican", u"Quit Magican"));
}

TEST(MagicanTrayTest, OtherLanesSlotIntoDesktopOrder) {
  TrayMenu menu;
  menu.SetOwned(menu.AddDuty({Item(TraySlot::kApp, u"Restart Magican"),
                              Item(TraySlot::kApp, u"Quit Magican")}),
                true);
  menu.SetOwned(
      menu.AddDuty({Item(TraySlot::kQuickAutomate, u"Quick Automate…"),
                    Item(TraySlot::kOpenApp, u"Open App")}),
      true);
  // Added later, shown between Quick Automate and Open App.
  const TrayMenu::DutyId helper =
      menu.AddDuty({Item(TraySlot::kOrb, u"Ambient Orb"),
                    Item(TraySlot::kScreen, u"Screen")});
  // One lane's items may span groups.
  const TrayMenu::DutyId runtime = menu.AddDuty(
      {Item(TraySlot::kStatus, u"Status"), Item(TraySlot::kRuntime, u"Runtime"),
       Item(TraySlot::kRuntimeControls, u"Start"),
       Item(TraySlot::kRuntimeControls, u"Stop"),
       Item(TraySlot::kLogs, u"View Logs…")});
  const TrayMenu::DutyId settings =
      menu.AddDuty({Item(TraySlot::kSettings, u"Settings…")});

  menu.SetOwned(helper, true);
  menu.SetOwned(runtime, true);
  menu.SetOwned(settings, true);
  EXPECT_THAT(Labels(menu),
              ElementsAre(u"Status", u"Runtime", u"-", u"Quick Automate…",
                          u"Ambient Orb", u"Screen", u"Open App", u"-",
                          u"Start", u"Stop", u"-", u"Settings…", u"View Logs…",
                          u"-", u"Restart Magican", u"Quit Magican"));

  // A duty Desktop still owns leaves no stray separator behind.
  menu.SetOwned(runtime, false);
  EXPECT_THAT(Labels(menu),
              ElementsAre(u"Quick Automate…", u"Ambient Orb", u"Screen",
                          u"Open App", u"-", u"Settings…", u"-",
                          u"Restart Magican", u"Quit Magican"));

  menu.RemoveDuty(helper);
  menu.RemoveDuty(settings);
  EXPECT_THAT(Labels(menu), ElementsAre(u"Quick Automate…", u"Open App", u"-",
                                        u"Restart Magican", u"Quit Magican"));
}

TEST(MagicanTrayTest, ExecuteRunsOnlyShownItems) {
  TrayMenu menu;
  int restarts = 0;
  int quits = 0;
  const TrayMenu::DutyId app =
      menu.AddDuty({TrayItem(TraySlot::kApp, u"Restart Magican",
                             base::BindLambdaForTesting([&] { ++restarts; })),
                    TrayItem(TraySlot::kApp, u"Quit Magican",
                             base::BindLambdaForTesting([&] { ++quits; }))});
  menu.SetOwned(app, true);
  const std::vector<int> layout = menu.Layout();
  ASSERT_EQ(2u, layout.size());
  const int restart = layout.front();
  const int quit = layout.back();
  EXPECT_NE(kTraySeparator, restart);
  EXPECT_NE(restart, quit);

  EXPECT_TRUE(menu.Execute(quit));
  EXPECT_EQ(0, restarts);
  EXPECT_EQ(1, quits);

  menu.SetOwned(app, false);
  EXPECT_FALSE(menu.Execute(restart));
  EXPECT_EQ(0, restarts);
  EXPECT_FALSE(menu.Execute(kTraySeparator));
}

TEST(MagicanTrayTest, CommandIdsAreNotReused) {
  TrayMenu menu;
  const TrayMenu::DutyId first = menu.AddDuty({Item(TraySlot::kApp, u"A")});
  menu.SetOwned(first, true);
  const int first_id = menu.Layout().front();
  menu.RemoveDuty(first);
  EXPECT_EQ(nullptr, menu.FindItem(first_id));

  const TrayMenu::DutyId second = menu.AddDuty({Item(TraySlot::kApp, u"B")});
  menu.SetOwned(second, true);
  EXPECT_NE(first_id, menu.Layout().front());
  EXPECT_FALSE(menu.SetOwned(first, true));
}

TEST(MagicanTrayTest, ActionMayRemoveItsDuty) {
  TrayMenu menu;
  TrayMenu::DutyId duty;
  duty = menu.AddDuty(
      {TrayItem(TraySlot::kApp, u"Once",
                base::BindLambdaForTesting([&] { menu.RemoveDuty(duty); }))});
  menu.SetOwned(duty, true);
  EXPECT_TRUE(menu.Execute(menu.Layout().front()));
  EXPECT_THAT(menu.Layout(), IsEmpty());
}

TEST(MagicanTrayTest, DisabledRowsRefuseOldMenuCommands) {
  TrayMenu menu;
  int actions = 0;
  const auto duty = menu.AddDuty(
      {TrayItem(TraySlot::kScreen, u"Screenshot + Ask",
                base::BindLambdaForTesting([&]() { ++actions; }))});
  menu.SetOwned(duty, true);
  const int id = menu.CommandIdsFor(duty).front();
  EXPECT_TRUE(menu.SetEnabled(id, false));
  EXPECT_FALSE(menu.Execute(id));
  EXPECT_EQ(actions, 0);
  EXPECT_TRUE(menu.SetEnabled(id, true));
  EXPECT_TRUE(menu.Execute(id));
  EXPECT_EQ(actions, 1);
}

TEST(MagicanTrayTest, PendingApprovalTitle) {
  // Desktop: empty for zero, else the number (tray.rs:717-721).
  EXPECT_EQ(u"", PendingApprovalTitle(0));
  EXPECT_EQ(u"1", PendingApprovalTitle(1));
  EXPECT_EQ(u"42", PendingApprovalTitle(42));
  EXPECT_EQ(u"999", PendingApprovalTitle(999));
  // Clamped.
  EXPECT_EQ(u"", PendingApprovalTitle(-3));
  EXPECT_EQ(u"999+", PendingApprovalTitle(1000));
  EXPECT_EQ(u"999+", PendingApprovalTitle(2147483647));
}

TEST(MagicanTrayTest, ItemStartsEnabledAndCanBeDisabled) {
  const TrayItem enabled = Item(TraySlot::kApp, u"Quit Magican");
  EXPECT_TRUE(enabled.enabled);

  TrayItem status = Item(TraySlot::kStatus, u"Magican");
  status.enabled = false;
  TrayMenu menu;
  const TrayMenu::DutyId duty = menu.AddDuty({status});
  menu.SetOwned(duty, true);
  const TrayItem* shown = menu.FindItem(menu.Layout().front());
  ASSERT_TRUE(shown);
  EXPECT_FALSE(shown->enabled);
  EXPECT_EQ(u"Magican", shown->label);
}

TEST(MagicanTrayTest, SetLabelRewritesHiddenItems) {
  TrayMenu menu;
  const TrayMenu::DutyId duty =
      menu.AddDuty({Item(TraySlot::kStatus, u"Magican")});
  const std::vector<int> ids = menu.CommandIdsFor(duty);
  ASSERT_EQ(1u, ids.size());
  EXPECT_THAT(menu.CommandIdsFor(TrayMenu::DutyId()), IsEmpty());
  EXPECT_TRUE(menu.SetLabel(ids.front(), u"Magican · healthy"));
  EXPECT_FALSE(menu.SetLabel(ids.front(), u"Magican · healthy"));
  EXPECT_FALSE(menu.SetLabel(kTraySeparator, u"nope"));
  EXPECT_THAT(menu.Layout(), IsEmpty());
  menu.SetOwned(duty, true);
  EXPECT_THAT(Labels(menu), ElementsAre(u"Magican · healthy"));
}

base::DictValue StatusDict(bool needs_setup,
                           const char* health,
                           bool managed,
                           const char* runtime_name) {
  base::DictValue status;
  status.Set("needs_setup", needs_setup);
  status.Set("health", health);
  status.Set("runtime_managed", managed);
  status.Set("runtime_name", runtime_name);
  return status;
}

TEST(MagicanTrayTest, StatusLabelsFollowTheRuntimeDict) {
  const base::DictValue native =
      StatusDict(false, "healthy", true, "Native services");
  const TrayStatusLabels native_services = TrayLabelsFromStatus(native);
  EXPECT_EQ(u"Magican · healthy", native_services.status);
  EXPECT_EQ(u"Runtime: Native services", native_services.runtime);

  TrayStatusLabels setup =
      TrayLabelsFromStatus(StatusDict(true, "unknown", true, "none"));
  EXPECT_EQ(u"Setup required", setup.status);
  EXPECT_EQ(u"Runtime: Container managed", setup.runtime);

  TrayStatusLabels docker =
      TrayLabelsFromStatus(StatusDict(false, "checking", true, "Docker"));
  EXPECT_EQ(u"Magican · checking", docker.status);
  EXPECT_EQ(u"Runtime: Container (Docker)", docker.runtime);

  TrayStatusLabels local =
      TrayLabelsFromStatus(StatusDict(false, "", false, "local services"));
  EXPECT_EQ(u"Magican", local.status);
  EXPECT_EQ(u"Runtime: Local supervisor", local.runtime);

  TrayStatusLabels external =
      TrayLabelsFromStatus(StatusDict(false, "unreachable", false, "remote"));
  EXPECT_EQ(u"Magican · unreachable", external.status);
  EXPECT_EQ(u"Runtime: External engine", external.runtime);
}

TEST(MagicanTrayTest, StubTrayActionRefuses) {
  StubTrayActionHandler handler;
  EXPECT_FALSE(handler.Run(TrayAction::kScreenAsk));
  ASSERT_TRUE(handler.last().has_value());
  EXPECT_EQ(TrayAction::kScreenAsk, *handler.last());
  EXPECT_FALSE(handler.Run(TrayAction::kStopSupervisor));
  EXPECT_EQ(2, handler.run_count());
  EXPECT_EQ(TrayAction::kStopSupervisor, *handler.last());
}

TEST(MagicanTrayTest, TrayToolTip) {
  // Strings come from generated_resources.grd; the unit test suite loads it.
  EXPECT_EQ(u"Magican", TrayToolTip(0));
  EXPECT_EQ(u"Magican", TrayToolTip(-1));
  EXPECT_EQ(u"Magican: 1 pending approval", TrayToolTip(1));
  EXPECT_EQ(u"Magican: 7 pending approvals", TrayToolTip(7));
  EXPECT_EQ(u"Magican: 999+ pending approvals", TrayToolTip(5000));
}

}  // namespace
}  // namespace magican::shell
