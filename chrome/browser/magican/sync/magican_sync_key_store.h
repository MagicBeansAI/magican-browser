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
#include "chrome/browser/magican/sync/magican_sync_rotation.h"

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

// Runs on a blocking browser worker under a verified Workspace session. The
// pending operation survives interruption. The active item changes only after
// the exact durable hub receipt. The transport closure rechecks liveness.
std::optional<std::string> RotateStoredSyncKey(
    const std::string& sync_profile_id,
    const SyncRotationCheckpoint& checkpoint,
    bool may_start,
    SyncRotationExchange exchange);

// Retire a completed operation once the initiating document can receive its
// success. If that document went away, the next gesture recovers the receipt.
void AcknowledgeStoredSyncRotation(const std::string& sync_profile_id,
                                   const std::string& request_id);

}  // namespace magican::sync

#endif  // CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_KEY_STORE_H_
