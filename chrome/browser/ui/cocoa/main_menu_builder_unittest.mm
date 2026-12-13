// Copyright 2018 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#import "chrome/browser/ui/cocoa/main_menu_builder.h"

#include "base/strings/utf_string_conversions.h"
#include "chrome/app/chrome_command_ids.h"
#import "chrome/browser/app_controller_mac.h"
#include "chrome/browser/ui/cocoa/accelerators_cocoa.h"
#include "chrome/grit/generated_resources.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "testing/gtest_mac.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/l10n/l10n_util_mac.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/events/event_constants.h"

namespace {

using chrome::internal::MenuItemBuilder;

TEST(MainMenuBuilderTest, Separator) {
  NSMenuItem* item = MenuItemBuilder().is_separator().Build();
  EXPECT_TRUE([item isSeparatorItem]);
  EXPECT_EQ(0, [item tag]);
}

TEST(MainMenuBuilderTest, SeparatorWithTag) {
  NSMenuItem* item = MenuItemBuilder().is_separator().tag(999).Build();
  EXPECT_TRUE([item isSeparatorItem]);
  EXPECT_EQ(999, [item tag]);
}

TEST(MainMenuBuilderTest, CommandId) {
  NSMenuItem* item =
      MenuItemBuilder(IDS_NEW_TAB).command_id(IDC_NEW_TAB).Build();
  EXPECT_EQ(@selector(commandDispatch:), [item action]);
  EXPECT_FALSE([item target]);
  EXPECT_NSEQ(l10n_util::GetNSStringWithFixup(IDS_NEW_TAB), [item title]);
  EXPECT_EQ(IDC_NEW_TAB, [item tag]);
  EXPECT_NSEQ(@"t", [item keyEquivalent]);
  EXPECT_EQ(NSEventModifierFlagCommand, [item keyEquivalentModifierMask]);
}

TEST(MainMenuBuilderTest, CustomTargetAction) {
  NSObject* target = [[NSObject alloc] init];

  NSMenuItem* item = MenuItemBuilder(IDS_PREFERENCES)
                         .target(target)
                         .action(@selector(fooBar:))
                         .Build();
  EXPECT_NSEQ(l10n_util::GetNSStringWithFixup(IDS_PREFERENCES), [item title]);

  EXPECT_EQ(target, [item target]);
  EXPECT_EQ(@selector(fooBar:), [item action]);
  EXPECT_EQ(0, [item tag]);
}

TEST(MainMenuBuilderTest, Submenu) {
  NSMenuItem* item =
      MenuItemBuilder(IDS_EDIT)
          .tag(123)
          .submenu({
            MenuItemBuilder(IDS_CUT).tag(456).action(@selector(first:)),
                MenuItemBuilder(IDS_COPY).tag(789).action(@selector(second:)),
          })
          .Build();

  EXPECT_EQ(123, [item tag]);
  EXPECT_NSEQ(l10n_util::GetNSStringWithFixup(IDS_EDIT), [item title]);
  // These are hooked up by AppKit's -setSubmenu:.
  EXPECT_EQ([item submenu], [item target]);
  EXPECT_EQ(@selector(submenuAction:), [item action]);

  NSMenu* submenu = [item submenu];
  EXPECT_TRUE(submenu);

  ASSERT_EQ(2u, [submenu numberOfItems]);

  NSMenuItem* subitem = [submenu itemAtIndex:0];
  EXPECT_EQ(456, [subitem tag]);
  EXPECT_EQ(@selector(first:), [subitem action]);
  EXPECT_NSEQ(l10n_util::GetNSStringWithFixup(IDS_CUT), [subitem title]);

  subitem = [submenu itemAtIndex:1];
  EXPECT_EQ(789, [subitem tag]);
  EXPECT_EQ(@selector(second:), [subitem action]);
  EXPECT_NSEQ(l10n_util::GetNSStringWithFixup(IDS_COPY), [subitem title]);
}

TEST(MainMenuBuilderTest, StringId) {
  NSMenuItem* item = MenuItemBuilder(IDS_NEW_TAB_MAC).Build();
  EXPECT_NSEQ(l10n_util::GetNSStringWithFixup(IDS_NEW_TAB_MAC), [item title]);
}

TEST(MainMenuBuilderTest, StringIdWithArg) {
  std::u16string product_name(u"MyAppIsTotallyAwesome");
  NSMenuItem* item =
      MenuItemBuilder(IDS_ABOUT_MAC).string_format_1(product_name).Build();

  EXPECT_NSEQ(l10n_util::GetNSStringF(IDS_ABOUT_MAC, product_name),
              [item title]);
}

TEST(MainMenuBuilderTest, Disabled) {
  NSMenuItem* item = MenuItemBuilder(IDS_NEW_TAB_MAC).remove_if(true).Build();
  EXPECT_EQ(nil, item);

  item = MenuItemBuilder(IDS_NEW_TAB_MAC).remove_if(false).Build();
  EXPECT_NSEQ(l10n_util::GetNSStringWithFixup(IDS_NEW_TAB_MAC), [item title]);
}

TEST(MainMenuBuilderTest, Hidden) {
  NSMenuItem* item = MenuItemBuilder(IDS_NEW_TAB_MAC).set_hidden(true).Build();
  EXPECT_EQ(true, [item isHidden]);
}

TEST(MainMenuBuilderTest, MagicanSettingsFollowsSettings) {
  NSMenu* mainMenu = chrome::BuildMainMenu(nil, nil, u"", /*is_pwa=*/false,
                                           /*is_rtl=*/false);
  NSMenu* appMenu = [mainMenu itemAtIndex:0].submenu;
  NSMenuItem* settings = [appMenu itemWithTag:IDC_OPTIONS];
  NSMenuItem* magican = [appMenu itemWithTag:IDC_MAGICAN_SETTINGS];
  ASSERT_TRUE(settings);
  ASSERT_TRUE(magican);
  EXPECT_EQ([appMenu indexOfItem:settings] + 1, [appMenu indexOfItem:magican]);
  EXPECT_NSEQ(l10n_util::GetNSStringWithFixup(IDS_MAGICAN_SETTINGS),
              magican.title);
  // Command-Shift-Comma. Shift is folded into the "<" key equivalent.
  EXPECT_NSEQ(@"<", magican.keyEquivalent);
  EXPECT_EQ(NSEventModifierFlagCommand, magican.keyEquivalentModifierMask);
  EXPECT_EQ(@selector(showMagicanSettings:), magican.action);
  EXPECT_NSEQ(@",", settings.keyEquivalent);
  EXPECT_EQ(NSEventModifierFlagCommand, settings.keyEquivalentModifierMask);

  NSMenu* pwaMenu = chrome::BuildMainMenu(nil, nil, u"", /*is_pwa=*/true,
                                          /*is_rtl=*/false);
  EXPECT_EQ(nil, [[pwaMenu itemAtIndex:0].submenu
                      itemWithTag:IDC_MAGICAN_SETTINGS]);
}

TEST(MainMenuBuilderTest, NotchRunsDoesNotShareReloadKeys) {
  NSMenu* main_menu = chrome::BuildMainMenu(nil, nil, u"", /*is_pwa=*/false,
                                           /*is_rtl=*/false);
  NSMenu* view_menu = [main_menu itemWithTag:IDC_VIEW_MENU].submenu;
  NSMenuItem* notch_runs = [view_menu itemWithTag:IDC_MAGICAN_NOTCH_RUNS];
  ASSERT_TRUE(notch_runs);
  EXPECT_EQ(@selector(showMagicanNotchRuns:), notch_runs.action);
  EXPECT_TRUE([view_menu itemWithTag:IDC_RELOAD_BYPASSING_CACHE]);

  auto* keymap = AcceleratorsCocoa::GetInstance();
  const auto* notch = keymap->GetAcceleratorForCommand(IDC_MAGICAN_NOTCH_RUNS);
  const auto* hard_reload =
      keymap->GetAcceleratorForCommand(IDC_RELOAD_BYPASSING_CACHE);
  const auto* reload = keymap->GetAcceleratorForCommand(IDC_RELOAD);
  ASSERT_TRUE(notch);
  ASSERT_TRUE(hard_reload);
  ASSERT_TRUE(reload);
  EXPECT_EQ(ui::VKEY_R, notch->key_code());
  EXPECT_EQ(ui::VKEY_R, hard_reload->key_code());
  EXPECT_EQ(ui::VKEY_R, reload->key_code());
  EXPECT_EQ(ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN, notch->modifiers());
  EXPECT_EQ(ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN | ui::EF_ALT_DOWN,
            hard_reload->modifiers());
  EXPECT_EQ(ui::EF_COMMAND_DOWN, reload->modifiers());
}

TEST(MainMenuBuilderTest, CloseWindowKeyEquivalentApp) {
  // Close Window shortcut for browser mode.
  NSMenu* mainMenu = chrome::BuildMainMenu(nil, nil, u"", /* is_pwa */ false,
                                           /* is_rtl */ false);

  // First comes the App menu, then the File menu.
  const int kFileMenuItemIndex = 1;

  NSMenuItem* fileMenuItem = [mainMenu itemArray][kFileMenuItemIndex];
  NSMenuItem* closeWindowMenuItem =
      [[fileMenuItem submenu] itemWithTag:IDC_CLOSE_WINDOW];
  EXPECT_TRUE([@"W" isEqualToString:closeWindowMenuItem.keyEquivalent]);

  // Close Window shortcut for PWAs.
  mainMenu = chrome::BuildMainMenu(nil, nil, u"", /* is_pwa */ true,
                                   /* is_rtl */ false);

  fileMenuItem = [mainMenu itemArray][kFileMenuItemIndex];
  closeWindowMenuItem = [[fileMenuItem submenu] itemWithTag:IDC_CLOSE_WINDOW];
  EXPECT_TRUE([@"w" isEqualToString:closeWindowMenuItem.keyEquivalent]);
}

}  // namespace
