// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_passphrase.h"

#include <optional>

#include "chrome/browser/magican/sync/magican_sync_prefs.h"
#include "components/sync/base/passphrase_enums.h"
#include "components/sync_preferences/testing_pref_service_syncable.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::sync {
namespace {

// The fixtures drive the same FreshSetApplyConfirmed gate the glue's Apply
// uses to drop kFreshSetApplyPendingPref: the pref may clear only after the
// initialized transport for the staged identity confirms the required apply.

TEST(MagicanSyncPassphraseTest, CachedCustomStartupKeepsRecoveryPref) {
  sync_preferences::TestingPrefServiceSyncable prefs;
  RegisterProfilePrefs(prefs.registry());
  prefs.SetBoolean(kFreshSetApplyPendingPref, true);
  // Restart with a cached custom passphrase type. The first observer pass
  // runs on construction, before the engine initializes; while it does,
  // IsPassphraseRequired() reports false (kUnknownDuringInitialization) and
  // GetPassphraseType() reads the cache, so the pass sees "custom and not
  // required" without the current engine confirming anything. The recovery
  // pref must survive.
  if (FreshSetApplyConfirmed(syncer::PassphraseType::kCustomPassphrase,
                             /*passphrase_required=*/false,
                             /*engine_initialized=*/false)) {
    prefs.ClearPref(kFreshSetApplyPendingPref);
  }
  EXPECT_TRUE(prefs.GetBoolean(kFreshSetApplyPendingPref));
}

TEST(MagicanSyncPassphraseTest, InitializedWrongKeyKeepsRecoveryPref) {
  sync_preferences::TestingPrefServiceSyncable prefs;
  RegisterProfilePrefs(prefs.registry());
  prefs.SetBoolean(kFreshSetApplyPendingPref, true);
  // Initialized, custom Nigori, but the key on this Mac did not decrypt it:
  // the service still asks for the passphrase, so the apply has not
  // completed and the pref must survive.
  if (FreshSetApplyConfirmed(syncer::PassphraseType::kCustomPassphrase,
                             /*passphrase_required=*/true,
                             /*engine_initialized=*/true)) {
    prefs.ClearPref(kFreshSetApplyPendingPref);
  }
  EXPECT_TRUE(prefs.GetBoolean(kFreshSetApplyPendingPref));
}

TEST(MagicanSyncPassphraseTest, InitializedCustomDecryptClearsRecoveryPref) {
  sync_preferences::TestingPrefServiceSyncable prefs;
  RegisterProfilePrefs(prefs.registry());
  prefs.SetBoolean(kFreshSetApplyPendingPref, true);
  // A genuine completed apply: the initialized transport for the staged
  // identity reports the custom passphrase in use and not required — the key
  // on this Mac decrypts the hub's Nigori and the selected types are
  // applying — so the glue drops the pref.
  if (FreshSetApplyConfirmed(syncer::PassphraseType::kCustomPassphrase,
                             /*passphrase_required=*/false,
                             /*engine_initialized=*/true)) {
    prefs.ClearPref(kFreshSetApplyPendingPref);
  }
  EXPECT_FALSE(prefs.GetBoolean(kFreshSetApplyPendingPref));
}

TEST(MagicanSyncPassphraseTest, NonCustomTypesNeverConfirmApply) {
  // Keystore Nigori or no cached type can never be the Magican apply, even
  // initialized and not asking for a passphrase.
  EXPECT_FALSE(FreshSetApplyConfirmed(
      syncer::PassphraseType::kKeystorePassphrase,
      /*passphrase_required=*/false, /*engine_initialized=*/true));
  EXPECT_FALSE(FreshSetApplyConfirmed(
      std::nullopt, /*passphrase_required=*/false,
      /*engine_initialized=*/true));
}

}  // namespace
}  // namespace magican::sync
