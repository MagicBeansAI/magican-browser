// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/sync_settings_state.h"

#include <utility>

#include "base/files/file_path.h"
#include "base/values.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "content/public/test/browser_task_environment.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::settings_ui {
namespace {

TEST(SyncSettingsStateTest, RelaunchNoticeSurvivesReopeningOriginatingProfile) {
  content::BrowserTaskEnvironment task_environment;
  const base::FilePath other_profile(FILE_PATH_LITERAL("Profile 2"));
  {
    const base::FilePath requester(FILE_PATH_LITERAL("Profile 1"));
    EXPECT_FALSE(HasNewProfileRelaunch(requester));
    RecordNewProfileRelaunch(requester);
  }

  const base::FilePath reopened(FILE_PATH_LITERAL("Profile 1"));
  EXPECT_TRUE(HasNewProfileRelaunch(reopened));
  EXPECT_FALSE(HasNewProfileRelaunch(other_profile));
  DismissNewProfileRelaunch(reopened);
  EXPECT_FALSE(HasNewProfileRelaunch(reopened));
}

TEST(SyncSettingsStateTest, HistoryNeedsBothEncryptedTypesAndUnlock) {
  const auto incomplete = GetWorkspaceSyncHistoryState(
      {syncer::HISTORY}, /*unlocked=*/true, /*opted_in=*/true);
  EXPECT_FALSE(incomplete.supported);
  EXPECT_FALSE(incomplete.enabled);
  EXPECT_FALSE(incomplete.can_enable);

  const auto locked = GetWorkspaceSyncHistoryState(
      syncer::kMagicanEncryptedHistoryTypes, /*unlocked=*/false,
      /*opted_in=*/true);
  EXPECT_TRUE(locked.supported);
  EXPECT_FALSE(locked.enabled);
  EXPECT_FALSE(locked.can_enable);

  const auto opted_out = GetWorkspaceSyncHistoryState(
      syncer::kMagicanEncryptedHistoryTypes, /*unlocked=*/true,
      /*opted_in=*/false);
  EXPECT_TRUE(opted_out.can_enable);
  EXPECT_FALSE(opted_out.enabled);

  EXPECT_TRUE(GetWorkspaceSyncHistoryState(
                  syncer::kMagicanEncryptedHistoryTypes, /*unlocked=*/true,
                  /*opted_in=*/true)
                  .enabled);
}

TEST(SyncSettingsStateTest, OpenTabsMatchTheSignInSetNotWorkspaceGeneration) {
  const auto binding = base::DictValue()
                           .Set("sign_in_set", "personal")
                           .Set("workspace_generation", "current");
  auto status = base::DictValue().Set("binding_target", binding.Clone());
  auto profile = base::DictValue().Set("sign_in_binding", binding.Clone());
  EXPECT_TRUE(HasWorkspaceSyncTabsBinding(status, profile, "personal"));

  profile.FindDict("sign_in_binding")->Set("sign_in_set", "shared");
  EXPECT_FALSE(HasWorkspaceSyncTabsBinding(status, profile, "personal"));

  profile.Set("sign_in_binding", binding.Clone());
  status.FindDict("binding_target")->Set("workspace_generation", "replacement");
  EXPECT_TRUE(HasWorkspaceSyncTabsBinding(status, profile, "personal"));

  status.Set("binding_target", binding.Clone());
  profile.FindDict("sign_in_binding")
      ->Set("workspace_generation", "previous");
  EXPECT_TRUE(HasWorkspaceSyncTabsBinding(status, profile, "personal"));

  // Schema-2 set-only bindings omit workspace_generation altogether.
  status.FindDict("binding_target")->Remove("workspace_generation");
  profile.FindDict("sign_in_binding")->Remove("workspace_generation");
  EXPECT_TRUE(HasWorkspaceSyncTabsBinding(status, profile, "personal"));

  EXPECT_FALSE(HasWorkspaceSyncTabsBinding(status, profile, ""));
  EXPECT_FALSE(HasWorkspaceSyncTabsBinding(status, profile, "shared"));

  status.Set("binding_target", binding.Clone());
  profile.Remove("sign_in_binding");
  EXPECT_FALSE(HasWorkspaceSyncTabsBinding(status, profile, "personal"));
}

TEST(SyncSettingsStateTest,
     PairedTabsMatchPrincipalAndSetNotWorkspaceGeneration) {
  base::DictValue binding;
  binding.Set("sign_in_set", "personal");
  binding.Set("workspace_generation", "current");
  base::DictValue profile;
  profile.Set("id", "profile");
  profile.Set("confirmed", true);
  profile.Set("joined", true);
  base::DictValue offer;
  offer.Set("principal", "owner");
  offer.Set("workspace_id", "work");
  offer.Set("binding", std::move(binding));
  offer.Set("profile", std::move(profile));

  EXPECT_TRUE(
      HasPairedWorkspaceTabsBinding(offer, "owner", "personal", "profile"));
  // A workspace that shares Personal's set uses the same hub profile, even
  // when the offer's workspace generation was rotated or removed.
  offer.FindDict("binding")->Set("workspace_generation", "older");
  EXPECT_TRUE(
      HasPairedWorkspaceTabsBinding(offer, "owner", "personal", "profile"));
  offer.FindDict("binding")->Remove("workspace_generation");
  EXPECT_TRUE(
      HasPairedWorkspaceTabsBinding(offer, "owner", "personal", "profile"));
  EXPECT_FALSE(
      HasPairedWorkspaceTabsBinding(offer, "other", "personal", "profile"));
  EXPECT_FALSE(
      HasPairedWorkspaceTabsBinding(offer, "owner", "shared", "profile"));
  EXPECT_FALSE(
      HasPairedWorkspaceTabsBinding(offer, "owner", "personal", "profile-2"));
  offer.FindDict("profile")->Set("confirmed", false);
  EXPECT_FALSE(
      HasPairedWorkspaceTabsBinding(offer, "owner", "personal", "profile"));
  offer.FindDict("profile")->Set("confirmed", true);
  offer.FindDict("profile")->Remove("joined");
  EXPECT_FALSE(
      HasPairedWorkspaceTabsBinding(offer, "owner", "personal", "profile"));
}

TEST(SyncSettingsStateTest, ResolvesMappedSetDirectorySafely) {
  base::DictValue mappings;
  mappings.Set("owner/personal", "Default");
  mappings.Set("owner/shared-set", "Profile 3");
  mappings.Set("owner/escape", "../Profile 4");
  mappings.Set("owner/nested", "Profile 4/Sub");

  EXPECT_EQ("Default",
            ResolveSignInSetProfileDirectory(mappings, "owner", "personal"));
  EXPECT_EQ("Profile 3",
            ResolveSignInSetProfileDirectory(mappings, "owner", "shared-set"));
  EXPECT_FALSE(ResolveSignInSetProfileDirectory(mappings, "other", "personal"));
  EXPECT_FALSE(ResolveSignInSetProfileDirectory(mappings, "owner", "missing"));
  EXPECT_FALSE(ResolveSignInSetProfileDirectory(mappings, "owner", "escape"));
  EXPECT_FALSE(ResolveSignInSetProfileDirectory(mappings, "owner", "nested"));
  EXPECT_FALSE(ResolveSignInSetProfileDirectory(mappings, "", "personal"));
}

TEST(SyncSettingsStateTest, CreationReadsPolicyAgainAfterProfileScan) {
  TestingPrefServiceSimple local_state;
  local_state.registry()->RegisterBooleanPref(prefs::kBrowserAddPersonEnabled,
                                              true);
  local_state.registry()->RegisterBooleanPref(prefs::kForceBrowserSignin,
                                              false);
  EXPECT_TRUE(CanCreateSyncBrowserProfile(&local_state));

  local_state.SetBoolean(prefs::kBrowserAddPersonEnabled, false);
  EXPECT_FALSE(CanCreateSyncBrowserProfile(&local_state));
  local_state.SetBoolean(prefs::kBrowserAddPersonEnabled, true);
  local_state.SetBoolean(prefs::kForceBrowserSignin, true);
  EXPECT_FALSE(CanCreateSyncBrowserProfile(&local_state));
}

TEST(SyncSettingsStateTest, ReservationLastsUntilTheFinalOperationReference) {
  content::BrowserTaskEnvironment task_environment;
  auto join = SyncIdHold::TryAcquire("first");
  ASSERT_TRUE(join);
  auto callback = join;
  EXPECT_FALSE(SyncIdHold::TryAcquire("first"));
  EXPECT_TRUE(SyncIdHold::TryAcquire("second"));
  join.reset();
  EXPECT_FALSE(SyncIdHold::TryAcquire("first"));
  callback.reset();
  EXPECT_TRUE(SyncIdHold::TryAcquire("first"));
}

}  // namespace
}  // namespace magican::settings_ui
