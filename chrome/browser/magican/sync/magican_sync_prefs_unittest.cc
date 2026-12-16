// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_prefs.h"

#include "base/functional/bind.h"
#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "components/pref_registry/pref_registry_syncable.h"
#include "components/sync/base/data_type.h"
#include "components/sync/base/pref_names.h"
#include "components/sync_preferences/testing_pref_service_syncable.h"
#include "testing/gtest/include/gtest/gtest.h"

#include <set>
#include <string>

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

TEST(MagicanSyncPrefsTest, PipeScopeRequiresExactProfileAndCompleteIdentity) {
  sync_preferences::TestingPrefServiceSyncable prefs;
  RegisterProfilePrefs(prefs.registry());
  prefs.SetString(kSyncProfileIdPref, kId);
  prefs.SetString(kSyncRoutePref, kRoutePipe);
  auto scope = base::DictValue().Set("owner", "/user/Default")
      .Set("principal", "owner").Set("origin", "https://engine.example/")
      .Set("workspace", "work").Set("device", "device")
      .Set("server", "server").Set("peer", "peer")
      .Set("sync_profile", kId);
  prefs.SetDict(kSyncPipeScopePref, scope.Clone());
  auto settings = ReadSyncSettings(prefs);
  ASSERT_TRUE(settings);
  ASSERT_TRUE(settings->pipe_scope);
  EXPECT_EQ(settings->pipe_scope->workspace, "work");
  EXPECT_EQ(settings->pipe_scope->owner, "/user/Default");
  scope.Set("sync_profile", "sp_11111111111111111111111111111111");
  prefs.SetDict(kSyncPipeScopePref, scope.Clone());
  EXPECT_FALSE(ReadSyncSettings(prefs));
  scope.Set("sync_profile", kId);
  scope.Remove("workspace");
  prefs.SetDict(kSyncPipeScopePref, std::move(scope));
  EXPECT_FALSE(ReadSyncSettings(prefs));
}

TEST(MagicanSyncPrefsTest, TypeTogglesDefaultOnAndNeverEncryptableTypesHaveNone) {
  sync_preferences::TestingPrefServiceSyncable prefs;
  RegisterProfilePrefs(prefs.registry());
  EXPECT_TRUE(prefs.GetBoolean(kSyncBookmarksPref));
  EXPECT_TRUE(prefs.GetBoolean(kSyncTabsPref));
  EXPECT_TRUE(prefs.GetBoolean(kSyncPreferencesPref));
  // Passwords and priority preferences are never registered by Magican's own
  // registry; the Passwords opt-in is sync's dark PR35 pref (registered by
  // SyncPrefs::RegisterProfilePrefs, by hand in the fixtures below), and it
  // stays unregistered here.
  EXPECT_FALSE(prefs.FindPreference("magican.sync.passwords"));
  EXPECT_FALSE(prefs.FindPreference("magican.sync.priority_preferences"));

  prefs.SetBoolean(kSyncBookmarksPref, false);
  EXPECT_FALSE(prefs.GetBoolean(kSyncBookmarksPref));
  EXPECT_TRUE(prefs.GetBoolean(kSyncTabsPref));
}

TEST(MagicanSyncPrefsTest, PasswordsTypeFollowsExplicitPasswordsOptIn) {
  sync_preferences::TestingPrefServiceSyncable prefs;
  RegisterProfilePrefs(prefs.registry());
  // Registered by SyncPrefs::RegisterProfilePrefs in the browser; registered
  // here by hand like kMagicanSyncHistory below.
  prefs.registry()->RegisterBooleanPref(syncer::prefs::kMagicanSyncHistory,
                                        false);
  prefs.registry()->RegisterBooleanPref(syncer::prefs::kMagicanSyncPasswords,
                                        false);
  prefs.registry()->RegisterBooleanPref(syncer::prefs::kMagicanSyncExtensions,
                                        false);
  // Default off: a join stages no website logins (design profile.html §5).
  EXPECT_FALSE(SelectedMagicanSyncTypes(prefs, /*history_encrypted=*/true)
                   .Has(syncer::UserSelectableType::kPasswords));

  prefs.SetBoolean(syncer::prefs::kMagicanSyncPasswords, true);
  // The gate adds only Passwords: the staged set is the allowlist plus
  // Passwords, nothing the stock selection carries.
  EXPECT_EQ(SelectedMagicanSyncTypes(prefs, /*history_encrypted=*/true),
            syncer::UserSelectableTypeSet(
                {syncer::UserSelectableType::kBookmarks,
                 syncer::UserSelectableType::kTabs,
                 syncer::UserSelectableType::kPreferences,
                 syncer::UserSelectableType::kPasswords}));
}

TEST(MagicanSyncPrefsTest, DefaultStagedSelectionIsExactlyTheAllowlist) {
  sync_preferences::TestingPrefServiceSyncable prefs;
  RegisterProfilePrefs(prefs.registry());
  // SelectedMagicanSyncTypes reads both dark-gate opt-ins; register them with
  // their real defaults (off) like the fixtures above, so the default staged
  // join is measured against registered prefs.
  prefs.registry()->RegisterBooleanPref(syncer::prefs::kMagicanSyncHistory,
                                        false);
  prefs.registry()->RegisterBooleanPref(syncer::prefs::kMagicanSyncPasswords,
                                        false);
  prefs.registry()->RegisterBooleanPref(syncer::prefs::kMagicanSyncExtensions,
                                        false);
  // A fresh stock selection defaults to Sync Everything (sync's
  // kSyncKeepEverythingSynced registers true), which expands to every
  // registered selectable group, Autofill included. The glue stages exactly
  // SelectedMagicanSyncTypes instead of composing the stock selection in, so
  // the default staged join admits the allowlist only — Autofill, History,
  // and Passwords all stay out.
  const auto staged =
      SelectedMagicanSyncTypes(prefs, /*history_encrypted=*/true);
  EXPECT_EQ(staged, syncer::UserSelectableTypeSet(
                        {syncer::UserSelectableType::kBookmarks,
                         syncer::UserSelectableType::kTabs,
                         syncer::UserSelectableType::kPreferences}));
  EXPECT_FALSE(staged.Has(syncer::UserSelectableType::kAutofill));
  EXPECT_FALSE(staged.Has(syncer::UserSelectableType::kHistory));
  EXPECT_FALSE(staged.Has(syncer::UserSelectableType::kPasswords));
}

TEST(MagicanSyncPrefsTest, SettingsToggleCoversThemeAndLookSyncTypes) {
  std::set<std::string> admitted;
  sync_preferences::TestingPrefServiceSyncable prefs;
  prefs.registry()->SetSyncableRegistrationCallback(base::BindRepeating(
      [](std::set<std::string>* paths, std::string_view path, uint32_t) {
        paths->insert(std::string(path));
      },
      &admitted));
  RegisterProfilePrefs(prefs.registry());
  magican::theme::RegisterProfilePrefs(prefs.registry());
  prefs.registry()->RegisterBooleanPref(syncer::prefs::kMagicanSyncHistory,
                                        false);
  prefs.registry()->RegisterBooleanPref(syncer::prefs::kMagicanSyncPasswords,
                                        false);
  prefs.registry()->RegisterBooleanPref(syncer::prefs::kMagicanSyncExtensions,
                                        false);
  prefs.registry()->SetSyncableRegistrationCallback({});

  // Theme, Look, and motion are admitted to preference sync; Magican's own
  // sync route and toggles stay local-only.
  EXPECT_TRUE(admitted.contains(magican::theme::kThemeIdPref));
  EXPECT_TRUE(admitted.contains(magican::theme::kAppearancePref));
  EXPECT_TRUE(admitted.contains(magican::theme::kThemeMotionPref));
  EXPECT_FALSE(admitted.contains(kSyncProfileIdPref));
  EXPECT_FALSE(admitted.contains(kSyncRoutePref));
  EXPECT_FALSE(admitted.contains(kSyncPreferencesPref));

  const auto all = SelectedMagicanSyncTypes(prefs, /*history_encrypted=*/true);
  EXPECT_TRUE(all.Has(syncer::UserSelectableType::kBookmarks));
  EXPECT_TRUE(all.Has(syncer::UserSelectableType::kTabs));
  EXPECT_TRUE(all.Has(syncer::UserSelectableType::kPreferences));
  EXPECT_FALSE(all.Has(syncer::UserSelectableType::kHistory));

  EXPECT_EQ("standard", magican::theme::ReadLook(prefs));
  ASSERT_TRUE(magican::theme::SaveLook(prefs, magican::theme::kTerminalLook));
  EXPECT_EQ("terminal", magican::theme::ReadLook(prefs));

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

TEST(MagicanSyncPrefsTest, FreshSetApplyDismissKeepsStagedIdentity) {
  sync_preferences::TestingPrefServiceSyncable prefs;
  RegisterProfilePrefs(prefs.registry());
  // The scoped Settings surface's "Not now" dismiss clears only the notice
  // pref (sync_settings_handler.cc syncDismissFreshSetApply); the staged
  // identity must survive so the owed apply still lands on the relaunch.
  prefs.SetString(kSyncProfileIdPref, kId);
  prefs.SetString(kSyncRoutePref, kRouteLocal);
  prefs.SetBoolean(kFreshSetApplyPendingPref, true);
  ASSERT_TRUE(ReadSyncSettings(prefs));

  prefs.ClearPref(kFreshSetApplyPendingPref);
  EXPECT_FALSE(prefs.GetBoolean(kFreshSetApplyPendingPref));
  std::optional<SyncSettings> settings = ReadSyncSettings(prefs);
  ASSERT_TRUE(settings);
  EXPECT_EQ(settings->sync_profile_id, kId);
  EXPECT_EQ(settings->route, SyncRoute::kLocal);
}

}  // namespace
}  // namespace magican::sync
