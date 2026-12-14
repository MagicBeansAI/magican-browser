// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_HISTORY_BATCHER_H_
#define CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_HISTORY_BATCHER_H_

class Profile;

namespace history {
class HistoryService;
}
namespace syncer {
class SyncService;
}

namespace magican::sync {

// Starts the native History-to-memory source for a Magican sync profile.
void StartHistoryBatcher(Profile& profile,
                         syncer::SyncService* sync,
                         history::HistoryService* history);

}  // namespace magican::sync

#endif  // CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_HISTORY_BATCHER_H_
