// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_SYNC_MAGICAN_BOOKMARK_JOIN_H_
#define CHROME_BROWSER_SYNC_MAGICAN_BOOKMARK_JOIN_H_

#include <string>

#include "base/functional/callback_forward.h"

class Profile;

namespace magican::sync {

enum class BookmarkJoinChoice { kKeep, kReplace };
enum class BookmarkJoinOutcome {
  kApplied,
  kWrongSet,
  kUnavailable,
  kBackupFailed,
  kUnreadable,
  kTooLarge,
};

// UI thread. The native caller supplies a verified sign-in-set fence tied to
// this Profile, its approved device-pipe lease and its selected sync profile.
// Starts bookmark sync only after the exact untracked model has been armed.
// Replace also requires a local restore file that still matches the model.
void StageBookmarkJoin(
    Profile& profile,
    std::string expected_sync_profile_id,
    BookmarkJoinChoice choice,
    base::RepeatingCallback<bool()> current_sign_in_set,
    base::OnceClosure start_bookmark_sync,
    base::OnceCallback<void(BookmarkJoinOutcome)> reply,
    std::string attempt_id = {});

}  // namespace magican::sync

#endif  // CHROME_BROWSER_SYNC_MAGICAN_BOOKMARK_JOIN_H_
