// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/sync_settings_state.h"

#include "base/files/file_path.h"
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
