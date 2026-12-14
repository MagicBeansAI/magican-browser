// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_KEY_STORE_H_
#define CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_KEY_STORE_H_

#include <cstdint>
#include <optional>
#include <string>

#include "base/functional/callback_forward.h"
#include "chrome/browser/magican/sync/magican_sync_key.h"

namespace magican::sync {

// The sync keys in the login Keychain: one generic password per sync
// profile, with the sync profile ID as the account. The
// item is this browser's own (made here, so its ACL lets this browser read it
// without a prompt); reads never show UI. macOS only: elsewhere there is no
// store, so no key loads and only DEVICE_INFO syncs.

// Both run the Keychain call on a background sequence and reply on the
// calling sequence.
void ReadSyncKey(const std::string& sync_profile_id,
                 base::OnceCallback<void(std::optional<StoredSyncKey>)> reply);
// Refuses to replace an existing key (`replace` false): a second "create" or
// "join" on a Mac that already holds the profile's key fails.
void WriteSyncKey(const std::string& sync_profile_id,
                  const StoredSyncKey& key,
                  bool replace,
                  base::OnceCallback<void(bool)> reply);

// Prepared rotation leaves Chromium and the old hub untouched. The replacement
// key and stable operation ID are saved together in Keychain before any later
// cutover. This API does not return either secret to the caller.
void PrepareSyncCodeRotation(const std::string& sync_profile_id,
                             const std::string& birthday,
                             int64_t version,
                             base::OnceCallback<void(bool)> reply);

}  // namespace magican::sync

#endif  // CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_KEY_STORE_H_
