// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_SYNC_JOIN_H_
#define CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_SYNC_JOIN_H_

#include <optional>
#include <string>

#include "base/values.h"
#include "chrome/browser/magican/sync/magican_sync_key.h"

class Profile;

namespace magican::edge {
struct EdgeSyncPipeAccess;
}

namespace magican::welcome {

// Blocking authenticated reads and confirmation over the exact device pipe.
std::optional<base::DictValue> FetchPairedSyncOffer(
    edge::EdgeSyncPipeAccess access,
    std::optional<base::DictValue> offered);

struct PairedBookmarkTarget {
  std::string sync_id;
  std::string mapping_key;
  std::string directory;
  bool personal;
  base::DictValue pending;
};

// UI thread. Resolve from the native offer and the current local profile map.
std::optional<PairedBookmarkTarget> ResolvePairedBookmarkTarget(
    const Profile& owner,
    const base::DictValue& offer,
    const edge::EdgeSyncPipeAccess& access);

struct VerifiedPairedSyncCode {
  enum class State { kUnavailable, kWrongCode, kVerified };
  State state = State::kUnavailable;
  std::optional<sync::SyncKey> key;
};

// Blocking. The key never leaves this process and is never installed here.
VerifiedPairedSyncCode VerifyPairedSyncCode(edge::EdgeSyncPipeAccess access,
                                            base::DictValue offered,
                                            sync::SyncKey key);

}  // namespace magican::welcome

#endif  // CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_SYNC_JOIN_H_
