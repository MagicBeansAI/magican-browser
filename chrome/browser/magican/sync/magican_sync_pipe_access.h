// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_PIPE_ACCESS_H_
#define CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_PIPE_ACCESS_H_

#include <optional>
#include <string>

#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "chrome/browser/magican/iroh/pipe_supervisor.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"

namespace magican::sync {

// The paired device pipe a remote hub is reached over. Edge owns the pairing
// and registers the provider at startup, so sync does not depend on Edge
// (Edge depends on automation and the browser UI).
struct SyncPipeAccess {
  SyncPipeAccess();
  SyncPipeAccess(const SyncPipeAccess&);
  SyncPipeAccess& operator=(const SyncPipeAccess&);
  ~SyncPipeAccess();

  scoped_refptr<iroh::VerifiedPipeLease> lease;
  std::string device_id;
  std::string bearer;
};

using SyncPipeAccessProvider =
    base::RepeatingCallback<std::optional<SyncPipeAccess>(
        const std::optional<SyncPipeScope>&)>;

// UI thread. A null provider clears it.
void SetSyncPipeAccessProvider(SyncPipeAccessProvider provider);

// UI thread. Empty when no provider is registered or it has no live pipe.
std::optional<SyncPipeAccess> GetSyncPipeAccess(
    const std::optional<SyncPipeScope>& scope);

}  // namespace magican::sync

#endif  // CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_PIPE_ACCESS_H_
