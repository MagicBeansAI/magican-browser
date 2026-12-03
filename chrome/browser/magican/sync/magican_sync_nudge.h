// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_NUDGE_H_
#define CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_NUDGE_H_

class Profile;

namespace syncer {
class SyncService;
}

namespace magican::sync {

// One long-poll of the hub's wait endpoint for this profile, for this run.
// No-op unless Magican sync started (RoutesFor is set). UI thread.
void StartNudge(Profile& profile, syncer::SyncService* service);

}  // namespace magican::sync

#endif  // CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_NUDGE_H_
