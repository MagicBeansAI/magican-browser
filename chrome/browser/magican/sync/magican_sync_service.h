// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_SERVICE_H_

#include <optional>
#include <string>

#include "base/memory/scoped_refptr.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"
#include "chrome/browser/magican/sync/magican_sync_routes.h"
#include "components/sync/engine/net/magican_sync_transport.h"

class Profile;

namespace magican::sync {

// For BuildSyncService (chrome/browser/sync/sync_service_factory.cc): the
// transport factory for `profile` when Magican sync is on for it (a valid
// sync profile and route in its prefs, read now: toggling needs a relaunch in
// v1), or a null callback. Also starts resolving the route, and keeps the
// profile's route and status for GetSyncStatus(). UI thread.
syncer::CreateMagicanSyncTransport CreateTransportFactory(
    Profile& profile,
    const std::string& user_agent);

// What the sync page shows (slice F4).
struct SyncStatus {
  enum class State {
    // Magican sync is not on for this profile in this run.
    kOff,
    // Waiting for the first answer.
    kStarting,
    kOk,
    // The hub answered 401 (CONNECTION_AUTH_ERROR): this Mac lost the
    // `browser_sync` capability or its membership, or the local token was
    // retired.
    kPaused,
    // No verified route, or the hub did not answer.
    kUnreachable,
  };
  State state = State::kOff;
  // For kPaused and kUnreachable: "Sync paused: …". Empty otherwise.
  std::string message;
};

// UI thread.
SyncStatus GetSyncStatus(Profile& profile);

// The routes this run's SyncService is using, or null when Magican sync did
// not start for this profile. The settings page's pending-relaunch check and
// the nudge share this object (its generation fencing is the transport's).
scoped_refptr<MagicanSyncRoutes> RoutesFor(Profile& profile);

// The settings those routes were built from, or nullopt when this run has no
// Magican transport. Compared with the prefs to decide that a relaunch is
// still waiting.
std::optional<SyncSettings> ActiveSyncSettings(Profile& profile);

}  // namespace magican::sync

#endif  // CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_SERVICE_H_
