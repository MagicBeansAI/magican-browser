// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "base/test/scoped_feature_list.h"
#include "chrome/browser/magican/everyday_magic/everyday_magic_enabled.h"
#include "chrome/browser/magican/menus/magican_menu_observer.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/pref_names.h"
#include "chrome/test/base/testing_profile.h"
#include "components/prefs/pref_service.h"
#include "content/public/test/browser_task_environment.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::menus {
namespace {

class EverydayMagicMenuTest : public testing::Test {
 protected:
  void None() { features_.InitWithEmptyFeatureAndFieldTrialLists(); }

  content::BrowserTaskEnvironment task_environment_;
  TestingProfile profile_;
  base::test::ScopedFeatureList features_;
};

TEST_F(EverydayMagicMenuTest, ToggleMatchesTheSettingsGet) {
  None();
  EXPECT_TRUE(EverydayMagicRowVisible(&profile_));
  EXPECT_TRUE(EverydayMagicItemEnabled(&profile_));
  EXPECT_TRUE(EverydayMagicItemChecked(&profile_));
  profile_.GetPrefs()->SetBoolean(prefs::kMagicanEverydayMagicEnabled, false);

  ToggleEverydayMagicFromMenu(&profile_);
  const base::DictValue empty;
  base::DictValue got =
      everyday_magic::ApplySettingsCommand(&profile_, "everydayMagicGet", empty);
  EXPECT_TRUE(got.FindBool("ok").value_or(false));
  EXPECT_TRUE(got.FindBool("value").value_or(false));
  EXPECT_TRUE(EverydayMagicItemChecked(&profile_));
  EXPECT_TRUE(
      profile_.GetPrefs()->GetBoolean(prefs::kMagicanEverydayMagicEnabled));

  ToggleEverydayMagicFromMenu(&profile_);
  got = everyday_magic::ApplySettingsCommand(&profile_, "everydayMagicGet",
                                             empty);
  EXPECT_TRUE(got.FindBool("ok").value_or(false));
  EXPECT_FALSE(got.FindBool("value").value_or(true));
  EXPECT_FALSE(EverydayMagicItemChecked(&profile_));
}

TEST_F(EverydayMagicMenuTest, OverrideDisablesTheItemAndRefusesTheToggle) {
  profile_.GetPrefs()->SetBoolean(prefs::kMagicanEverydayMagicEnabled, true);
  features_.InitAndDisableFeature(chrome::features::kMagicanEverydayMagic);
  EXPECT_TRUE(EverydayMagicRowVisible(&profile_));
  EXPECT_FALSE(EverydayMagicItemEnabled(&profile_));
  EXPECT_FALSE(EverydayMagicItemChecked(&profile_));

  ToggleEverydayMagicFromMenu(&profile_);
  EXPECT_TRUE(
      profile_.GetPrefs()->GetBoolean(prefs::kMagicanEverydayMagicEnabled));

  const base::DictValue empty;
  const base::DictValue got =
      everyday_magic::ApplySettingsCommand(&profile_, "everydayMagicGet", empty);
  EXPECT_TRUE(got.FindBool("value").value_or(false));
}

}  // namespace
}  // namespace magican::menus
