// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_prefs.h"

#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "components/pref_registry/pref_registry_syncable.h"
#include "components/sync/base/data_type.h"
#include "components/sync/base/pref_names.h"
#include "components/sync_preferences/testing_pref_service_syncable.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::sync {
namespace {

constexpr char kId[] = "sp_0123456789abcdef0123456789abcdef";

TEST(MagicanSyncPrefsTest, OffUntilBothPrefsAreValid) {
  sync_preferences::TestingPrefServiceSyncable prefs;
  RegisterProfilePrefs(prefs.registry());
  EXPECT_FALSE(ReadSyncSettings(prefs));

  prefs.SetString(kSyncProfileIdPref, kId);
  EXPECT_FALSE(ReadSyncSettings(prefs));
  prefs.SetString(kSyncRoutePref, "https");
  EXPECT_FALSE(ReadSyncSettings(prefs));

  prefs.SetString(kSyncRoutePref, kRouteLocal);
  std::optional<SyncSettings> settings = ReadSyncSettings(prefs);
  ASSERT_TRUE(settings);
  EXPECT_EQ(settings->sync_profile_id, kId);
  EXPECT_EQ(settings->route, SyncRoute::kLocal);

  prefs.SetString(kSyncRoutePref, kRoutePipe);
  EXPECT_EQ(ReadSyncSettings(prefs)->route, SyncRoute::kPipe);

  prefs.SetString(kSyncProfileIdPref, "sp_../../profiles");
  EXPECT_FALSE(ReadSyncSettings(prefs));
}

TEST(MagicanSyncPrefsTest, TypeTogglesDefaultOnAndNeverEncryptableTypesHaveNone) {
  sync_preferences::TestingPrefServiceSyncable prefs;
  RegisterProfilePrefs(prefs.registry());
  EXPECT_TRUE(prefs.GetBoolean(kSyncBookmarksPref));
  EXPECT_TRUE(prefs.GetBoolean(kSyncTabsPref));
  EXPECT_TRUE(prefs.GetBoolean(kSyncPreferencesPref));
  // Passwords and priority preferences are never syncable here.
  EXPECT_FALSE(prefs.FindPreference("magican.sync.passwords"));
  EXPECT_FALSE(prefs.FindPreference("magican.sync.priority_preferences"));

  prefs.SetBoolean(kSyncBookmarksPref, false);
  EXPECT_FALSE(prefs.GetBoolean(kSyncBookmarksPref));
  EXPECT_TRUE(prefs.GetBoolean(kSyncTabsPref));
}

TEST(MagicanSyncPrefsTest, SettingsToggleCoversThemeAndLookSyncTypes) {
  sync_preferences::TestingPrefServiceSyncable prefs;
  RegisterProfilePrefs(prefs.registry());
  magican::theme::RegisterProfilePrefs(prefs.registry());
  prefs.registry()->RegisterBooleanPref(syncer::prefs::kMagicanSyncHistory,
                                        false);

  const auto all = SelectedMagicanSyncTypes(prefs, /*history_encrypted=*/true);
  EXPECT_TRUE(all.Has(syncer::UserSelectableType::kBookmarks));
  EXPECT_TRUE(all.Has(syncer::UserSelectableType::kTabs));
  EXPECT_TRUE(all.Has(syncer::UserSelectableType::kPreferences));
  EXPECT_FALSE(all.Has(syncer::UserSelectableType::kHistory));

  // Settings carries the syncable theme and Look prefs.
  ASSERT_NE(nullptr, prefs.FindPreference(magican::theme::kThemeIdPref));
  ASSERT_NE(nullptr, prefs.FindPreference(magican::theme::kAppearancePref));
  ASSERT_NE(nullptr, prefs.FindPreference(magican::theme::kThemeMotionPref));
  EXPECT_EQ("standard", prefs.GetDict(magican::theme::kAppearancePref)
                            .FindString(magican::theme::kAppearanceLookKey)
                            .value_or(""));

  prefs.SetBoolean(kSyncPreferencesPref, false);
  const auto no_settings =
      SelectedMagicanSyncTypes(prefs, /*history_encrypted=*/true);
  EXPECT_FALSE(no_settings.Has(syncer::UserSelectableType::kPreferences));
  EXPECT_TRUE(no_settings.Has(syncer::UserSelectableType::kBookmarks));
  EXPECT_TRUE(no_settings.Has(syncer::UserSelectableType::kTabs));

  prefs.SetBoolean(kSyncPreferencesPref, true);
  prefs.SetBoolean(syncer::prefs::kMagicanSyncHistory, true);
  EXPECT_FALSE(SelectedMagicanSyncTypes(prefs, /*history_encrypted=*/false)
                   .Has(syncer::UserSelectableType::kHistory));
  EXPECT_TRUE(SelectedMagicanSyncTypes(prefs, /*history_encrypted=*/true)
                  .Has(syncer::UserSelectableType::kHistory));
}

TEST(MagicanSyncPrefsTest, ProfileIdShape) {
  EXPECT_TRUE(IsValidSyncProfileId(kId));
  EXPECT_FALSE(IsValidSyncProfileId(""));
  EXPECT_FALSE(IsValidSyncProfileId("sp_0123456789ABCDEF0123456789abcdef"));
  EXPECT_FALSE(IsValidSyncProfileId("sp_0123456789abcdef0123456789abcde"));
  EXPECT_FALSE(IsValidSyncProfileId("xx_0123456789abcdef0123456789abcdef"));
}

TEST(MagicanSyncPrefsTest, FreshSetApplyPendingDoesNotImplySyncSettings) {
  sync_preferences::TestingPrefServiceSyncable prefs;
  RegisterProfilePrefs(prefs.registry());
  // The fresh-create stage (magican_workspace_switcher.cc StageFreshSetSync)
  // flips this on the new set's profile; on its own it neither turns sync on
  // nor validates the identity prefs.
  EXPECT_FALSE(prefs.GetBoolean(kFreshSetApplyPendingPref));
  EXPECT_FALSE(ReadSyncSettings(prefs));
  prefs.SetBoolean(kFreshSetApplyPendingPref, true);
  EXPECT_FALSE(ReadSyncSettings(prefs));
}

}  // namespace
}  // namespace magican::sync
