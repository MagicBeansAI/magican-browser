// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/theme/magican_theme_preview.h"

#include <memory>
#include <string>
#include <vector>

#include "base/functional/bind.h"
#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "ui/base/unowned_user_data/unowned_user_data_host.h"

namespace magican::theme {
namespace {

TEST(ThemePickerSessionTest, InvalidIdsAndWindowIsolation) {
  ui::UnownedUserDataHost first;
  ui::UnownedUserDataHost second;
  ThemePickerSession first_picker(first, nullptr, {}, {});
  ThemePickerSession second_picker(second, nullptr, {}, {});

  first_picker.Preview("sorbet");
  ASSERT_TRUE(first_picker.palette());
  EXPECT_EQ(first_picker.palette()->id, "sorbet");
  EXPECT_FALSE(second_picker.palette());

  first_picker.Preview("not-a-theme");
  EXPECT_EQ(first_picker.palette()->id, "sorbet");
  first_picker.Clear();
  EXPECT_FALSE(first_picker.palette());
}

TEST(ThemePickerSessionTest, NotifiesPagesBeforeRepaintingNativeChrome) {
  ui::UnownedUserDataHost window;
  ThemePickerSession picker(window, nullptr, {}, {});
  std::vector<std::string> seen;
  auto frame = ThemePickerSession::Observe(base::BindRepeating(
      [](std::vector<std::string>* seen) { seen->push_back("frame"); }, &seen));
  auto page = ThemePickerSession::ObservePagePreview(base::BindRepeating(
      [](std::vector<std::string>* seen) { seen->push_back("page"); }, &seen));
  picker.Preview("retro-16bit");
  picker.Clear();
  EXPECT_EQ((std::vector<std::string>{"page", "frame", "page", "frame"}), seen);
}

TEST(ThemePickerSessionTest, TeardownClearsBeforeUnregisteringTheWindow) {
  ui::UnownedUserDataHost window;
  std::vector<std::string> seen;
  auto subscription = ThemePickerSession::Observe(base::BindRepeating(
      [](ui::UnownedUserDataHost* window, std::vector<std::string>* seen) {
        const auto* session = ThemePickerSession::Get(*window);
        EXPECT_TRUE(session);
        const auto* palette = session ? session->palette() : nullptr;
        seen->emplace_back(palette ? palette->id : std::string_view());
      },
      &window, &seen));

  {
    ThemePickerSession picker(window, nullptr, {}, {});
    picker.Preview("sorbet");
  }

  EXPECT_EQ(seen, (std::vector<std::string>{"sorbet", ""}));
  EXPECT_EQ(nullptr, ThemePickerSession::Get(window));
}

TEST(ThemePickerSessionTest, ClosePickerCannotLeaveAPreviewBehind) {
  ui::UnownedUserDataHost window;
  std::unique_ptr<ThemePickerSession> picker;
  picker = std::make_unique<ThemePickerSession>(
      window, nullptr,
      base::BindRepeating(
          [](std::unique_ptr<ThemePickerSession>* owner) { owner->reset(); },
          &picker),
      base::RepeatingCallback<void(int)>());
  picker->Preview("sorbet");
  ASSERT_TRUE(picker->palette());

  picker->ClosePicker();

  EXPECT_FALSE(picker);
  EXPECT_EQ(nullptr, ThemePickerSession::Get(window));
}

TEST(ThemePickerSessionTest, ClearKeepsThePickerOpenForTheNextPreview) {
  ui::UnownedUserDataHost window;
  ThemePickerSession picker(window, nullptr, {}, {});
  picker.Preview("sorbet");
  picker.Clear();
  EXPECT_FALSE(picker.palette());
  EXPECT_EQ(&picker, ThemePickerSession::Get(window));
  picker.Preview("sorbet");
  EXPECT_TRUE(picker.palette());
}

}  // namespace
}  // namespace magican::theme
