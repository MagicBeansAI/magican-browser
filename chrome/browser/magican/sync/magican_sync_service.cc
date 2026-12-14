// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_service.h"

#include <memory>
#include <optional>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/scoped_refptr.h"
#include "base/strings/strcat.h"
#include "base/supports_user_data.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/magican/sync/magican_sync_cycle_reporter.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"
#include "chrome/browser/magican/sync/magican_sync_routes.h"
#include "chrome/browser/magican/sync/magican_sync_transport.h"
#include "chrome/browser/profiles/profile.h"

namespace magican::sync {

namespace {

// The profile's routes, for GetSyncStatus(). Profile user data is destroyed
// on the UI thread with the profile.
const char kRoutesKey[] = "magican.sync.routes";

struct RoutesData : public base::SupportsUserData::Data {
  RoutesData(scoped_refptr<MagicanSyncRoutes> routes,
             scoped_refptr<MagicanSyncCycleReporter> reporter)
      : routes(std::move(routes)), reporter(std::move(reporter)) {}
  scoped_refptr<MagicanSyncRoutes> routes;
  scoped_refptr<MagicanSyncCycleReporter> reporter;
};

std::unique_ptr<syncer::MagicanSyncTransport> MakeTransport(
    scoped_refptr<MagicanSyncRoutes> routes,
    const std::string& user_agent,
    base::RepeatingClosure cycle_succeeded) {
  return std::make_unique<MagicanSyncTransportImpl>(
      std::move(routes), user_agent, std::move(cycle_succeeded));
}

}  // namespace

syncer::CreateMagicanSyncTransport CreateTransportFactory(
    Profile& profile,
    const std::string& user_agent) {
  std::optional<SyncSettings> settings = ReadSyncSettings(*profile.GetPrefs());
  if (!settings) {
    return syncer::CreateMagicanSyncTransport();
  }
  auto routes = base::MakeRefCounted<MagicanSyncRoutes>(std::move(*settings));
  routes->Refresh();
  // The cycle reporter rides the profile with the routes: once per
  // completed sync cycle it records last_synced_ms on this Mac's Desktop
  // device record (best effort, on the UI sequence, never blocking sync).
  auto reporter = base::MakeRefCounted<MagicanSyncCycleReporter>(
      routes, base::SequencedTaskRunner::GetCurrentDefault());
  profile.SetUserData(kRoutesKey,
                      std::make_unique<RoutesData>(routes, reporter));
  // Run on the sync engine's sequence, once per engine start. The routes are
  // thread-safe where the transport uses them; the reporter closure carries
  // its own reference and hops to the UI sequence.
  return base::BindRepeating(&MakeTransport, std::move(routes), user_agent,
                             reporter->cycle_succeeded_closure());
}

scoped_refptr<MagicanSyncRoutes> RoutesFor(Profile& profile) {
  auto* data = static_cast<RoutesData*>(profile.GetUserData(kRoutesKey));
  return data ? data->routes : nullptr;
}

std::optional<SyncSettings> ActiveSyncSettings(Profile& profile) {
  scoped_refptr<MagicanSyncRoutes> routes = RoutesFor(profile);
  if (!routes) {
    return std::nullopt;
  }
  return routes->settings();
}

SyncStatus GetSyncStatus(Profile& profile) {
  scoped_refptr<MagicanSyncRoutes> routes = RoutesFor(profile);
  SyncStatus status;
  if (!routes) {
    return status;
  }
  switch (routes->status()) {
    case MagicanSyncRoutes::Status::kStarting:
      status.state = SyncStatus::State::kStarting;
      break;
    case MagicanSyncRoutes::Status::kOk:
      status.state = SyncStatus::State::kOk;
      break;
    case MagicanSyncRoutes::Status::kPaused:
      status.state = SyncStatus::State::kPaused;
      status.message =
          "Sync paused: your Magician server no longer allows this Mac to "
          "sync this profile";
      break;
    case MagicanSyncRoutes::Status::kUnreachable:
      status.state = SyncStatus::State::kUnreachable;
      status.message = base::StrCat(
          {"Sync paused: can't reach ", routes->ServerLabel()});
      break;
  }
  return status;
}

}  // namespace magican::sync
