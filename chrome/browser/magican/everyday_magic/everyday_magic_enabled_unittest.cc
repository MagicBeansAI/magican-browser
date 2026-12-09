// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/everyday_magic_enabled.h"

#include <memory>

#include "base/test/scoped_feature_list.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/pref_names.h"
#include "chrome/test/base/testing_profile.h"
#include "components/prefs/pref_service.h"
#include "content/public/test/browser_task_environment.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::everyday_magic {
namespace {

class EverydayMagicEnabledTest : public testing::Test {
 protected:
  void None() { features_.InitWithEmptyFeatureAndFieldTrialLists(); }

  void SetPref(bool enabled) {
    profile_.GetPrefs()->SetBoolean(prefs::kMagicanEverydayMagicEnabled,
                                    enabled);
  }

  content::BrowserTaskEnvironment task_environment_;
  TestingProfile profile_;
  base::test::ScopedFeatureList features_;
};

TEST_F(EverydayMagicEnabledTest, PrefDecidesWhenTheFeatureIsNotOverridden) {
  None();
  EXPECT_FALSE(IsEnabled(&profile_));
  EXPECT_FALSE(AreFramesEnabled(&profile_));

  SetPref(true);
  EXPECT_TRUE(IsEnabled(&profile_));
  EXPECT_TRUE(AreFramesEnabled(&profile_));

  SetPref(false);
  EXPECT_FALSE(IsEnabled(&profile_));
  EXPECT_FALSE(AreFramesEnabled(&profile_));
}

TEST_F(EverydayMagicEnabledTest, CommandLineOverrideWinsOverThePref) {
  SetPref(true);
  features_.InitAndDisableFeature(chrome::features::kMagicanEverydayMagic);
  EXPECT_FALSE(IsEnabled(&profile_));
  EXPECT_FALSE(AreFramesEnabled(&profile_));

  features_.Reset();
  SetPref(false);
  features_.InitAndEnableFeature(chrome::features::kMagicanEverydayMagic);
  EXPECT_TRUE(IsEnabled(&profile_));
  EXPECT_TRUE(AreFramesEnabled(&profile_));
}

TEST_F(EverydayMagicEnabledTest, FramesFollowUnlessExplicitlyDisabled) {
  SetPref(true);
  features_.InitWithFeatures(
      {}, {chrome::features::kMagicanEverydayMagicFrames});
  EXPECT_TRUE(IsEnabled(&profile_));
  EXPECT_FALSE(AreFramesEnabled(&profile_));

  features_.Reset();
  SetPref(false);
  features_.InitWithFeatures(
      {chrome::features::kMagicanEverydayMagicFrames}, {});
  EXPECT_FALSE(IsEnabled(&profile_));
  EXPECT_FALSE(AreFramesEnabled(&profile_));

  features_.Reset();
  features_.InitWithFeatures(
      {chrome::features::kMagicanEverydayMagic,
       chrome::features::kMagicanEverydayMagicFrames},
      {});
  EXPECT_TRUE(IsEnabled(&profile_));
  EXPECT_TRUE(AreFramesEnabled(&profile_));
}

TEST_F(EverydayMagicEnabledTest, OffTheRecordAndGuestStayOff) {
  features_.InitAndEnableFeature(chrome::features::kMagicanEverydayMagic);
  SetPref(true);
  Profile* otr = profile_.GetPrimaryOTRProfile(/*create_if_needed=*/true);
  EXPECT_FALSE(IsEnabled(otr));
  EXPECT_FALSE(AreFramesEnabled(otr));

  TestingProfile::Builder builder;
  builder.SetGuestSession();
  std::unique_ptr<TestingProfile> guest = builder.Build();
  EXPECT_FALSE(IsEnabled(guest.get()));
  EXPECT_FALSE(AreFramesEnabled(guest.get()));
  EXPECT_FALSE(IsEnabled(nullptr));
}

TEST_F(EverydayMagicEnabledTest, HandlerRoundTripStoresThePref) {
  None();
  const base::DictValue empty;
  base::DictValue read =
      ApplySettingsCommand(&profile_, "everydayMagicGet", empty);
  EXPECT_TRUE(read.FindBool("ok").value_or(false));
  EXPECT_FALSE(read.FindBool("value").value_or(true));

  base::DictValue turn_on;
  turn_on.Set("enabled", true);
  base::DictValue stored =
      ApplySettingsCommand(&profile_, "everydayMagicSet", turn_on);
  EXPECT_TRUE(stored.FindBool("ok").value_or(false));
  EXPECT_TRUE(stored.FindBool("value").value_or(false));
  EXPECT_TRUE(
      profile_.GetPrefs()->GetBoolean(prefs::kMagicanEverydayMagicEnabled));
  EXPECT_TRUE(IsEnabled(&profile_));

  base::DictValue turn_off;
  turn_off.Set("enabled", false);
  stored = ApplySettingsCommand(&profile_, "everydayMagicSet", turn_off);
  EXPECT_TRUE(stored.FindBool("ok").value_or(false));
  EXPECT_FALSE(stored.FindBool("value").value_or(true));
  EXPECT_FALSE(IsEnabled(&profile_));

  base::DictValue extra;
  extra.Set("enabled", true);
  extra.Set("other", true);
  base::DictValue rejected =
      ApplySettingsCommand(&profile_, "everydayMagicSet", extra);
  EXPECT_FALSE(rejected.FindBool("ok").value_or(true));
  EXPECT_FALSE(
      profile_.GetPrefs()->GetBoolean(prefs::kMagicanEverydayMagicEnabled));

  base::DictValue noisy;
  noisy.Set("enabled", true);
  rejected = ApplySettingsCommand(&profile_, "everydayMagicGet", noisy);
  EXPECT_FALSE(rejected.FindBool("ok").value_or(true));
}

TEST_F(EverydayMagicEnabledTest, HandlerRefusesOffTheRecordAndKeepsTheParent) {
  None();
  SetPref(false);
  Profile* otr = profile_.GetPrimaryOTRProfile(/*create_if_needed=*/true);
  base::DictValue turn_on;
  turn_on.Set("enabled", true);
  base::DictValue refused =
      ApplySettingsCommand(otr, "everydayMagicSet", turn_on);
  EXPECT_FALSE(refused.FindBool("ok").value_or(true));
  EXPECT_FALSE(
      profile_.GetPrefs()->GetBoolean(prefs::kMagicanEverydayMagicEnabled));
  EXPECT_FALSE(IsEnabled(&profile_));

  features_.Reset();
  features_.InitAndDisableFeature(chrome::features::kMagicanEverydayMagic);
  SetPref(false);
  base::DictValue stored =
      ApplySettingsCommand(&profile_, "everydayMagicSet", turn_on);
  EXPECT_TRUE(stored.FindBool("value").value_or(false));
  EXPECT_TRUE(
      profile_.GetPrefs()->GetBoolean(prefs::kMagicanEverydayMagicEnabled));
  EXPECT_FALSE(IsEnabled(&profile_));
}

}  // namespace
}  // namespace magican::everyday_magic
