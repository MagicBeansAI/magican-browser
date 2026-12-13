// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_PASSPHRASE_H_
#define CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_PASSPHRASE_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback_forward.h"
#include "chrome/browser/magican/sync/magican_sync_key.h"

class Profile;

namespace syncer {
class SyncService;
}

namespace magican::sync {

// The passphrase glue (slice F3). For a profile in Magican sync, it:
//
// - keeps the selected types empty until the custom passphrase is in use and
//   the key is accepted, then selects the intersection of the v1 type prefs
//   (bookmarks, open tabs, PREFERENCES), each defaulting on and applied live
//   when its pref changes. (SyncUserSettingsImpl::RestrictToMagicanSyncTypes()
//   also keeps every never-encrypted type but DEVICE_INFO off, so "Settings"
//   is PREFERENCES only, and holds all user types back until the passphrase.)
// - on the Mac that made the key, sets it as the custom passphrase once the
//   hub's Nigori is known and not custom yet;
// - whenever the service asks for the passphrase, supplies it again: without a
//   Gaia ID the bootstrap token is never stored (design §5).
//
// BuildSyncService attaches it after the service is initialised. UI thread.
void AttachPassphraseGlue(Profile& profile, syncer::SyncService* service);

// For the sync page (slice F4). All UI thread; the Keychain work is
// asynchronous.
//
// Makes a sync key for the profile's sync profile on this, the first, Mac,
// and replies with its code to show. nullopt if Magican sync is not on for
// the profile, or this Mac already holds a key for it.
void CreateSyncKey(Profile& profile,
                   base::OnceCallback<void(std::optional<std::string>)> reply);
// Stores the key from a sync code typed on another Mac. False for a malformed
// code, or when this Mac already holds a key for the sync profile.
// Paired Welcome only. Persist the already verified key without enabling
// user types. An existing, identical key can be reused but never replaced.
void InstallVerifiedPairedSyncKey(Profile& profile,
                                  std::string_view sync_profile_id,
                                  const SyncKey& key,
                                  base::OnceCallback<void(bool)> reply);

// Temporarily admit BOOKMARKS after the bookmark processor has been armed.
// The durable pending-join pref keeps user types off on restart.
void AllowStagedBookmarkSync(Profile& profile, bool allow);

void JoinWithSyncCode(Profile& profile,
                      std::string_view code,
                      base::OnceCallback<void(bool)> reply);
// The code of the key this Mac made, to show again. nullopt when this Mac has
// no key, or it joined with a code (a joiner must not be able to display it).
void GetSyncCode(Profile& profile,
                 base::OnceCallback<void(std::optional<std::string>)> reply);

}  // namespace magican::sync

#endif  // CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_PASSPHRASE_H_
