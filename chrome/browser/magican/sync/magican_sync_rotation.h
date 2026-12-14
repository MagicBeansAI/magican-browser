// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_ROTATION_H_
#define CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_ROTATION_H_

#include <cstdint>
#include <optional>
#include <string>

#include "base/functional/function_ref.h"
#include "base/values.h"
#include "chrome/browser/magican/sync/magican_sync_key.h"

namespace magican::sync {

struct SyncRotationCheckpoint {
  std::string birthday;
  int64_t version;
};

struct SyncRotationRequest {
  SyncRotationCheckpoint checkpoint;
  std::string id;
  StoredSyncKey replacement;
};

using SyncRotationExchange =
    base::FunctionRef<std::optional<base::DictValue>(base::DictValue)>;

enum class SyncRotationResult { kCommitted, kRetired, kIncomplete };

// Replays the exact receipt if one exists. Otherwise reads, re-encrypts and
// sends the retained records directly to the verified hub. No keys or
// plaintext are placed in an outgoing request.
SyncRotationResult UploadSyncRotation(const SyncRotationRequest& rotation,
                                      const StoredSyncKey& active,
                                      bool may_upload,
                                      SyncRotationExchange exchange);

}  // namespace magican::sync

#endif  // CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_ROTATION_H_
