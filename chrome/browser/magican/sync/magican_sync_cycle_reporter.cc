// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_cycle_reporter.h"

#include <optional>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/sync/magican_sync_routes.h"

namespace magican::sync {

const char kSyncCompletedPath[] = "/api/magician/v2/devices/sync-completed";

namespace {
// A cycle's exchanges complete within seconds of each other; a nudged
// re-cycle inside the window collapses into the report it already produced.
// The engine's own minimum poll is five minutes, so steady-state reports
// stay sparse.
constexpr base::TimeDelta kMinReportInterval = base::Seconds(30);
constexpr base::TimeDelta kReportTimeout = base::Seconds(10);
}  // namespace

MagicanSyncCycleReporter::MagicanSyncCycleReporter(
    scoped_refptr<MagicanSyncRoutes> routes,
    scoped_refptr<base::SequencedTaskRunner> ui_task_runner)
    : base::RefCountedDeleteOnSequence<MagicanSyncCycleReporter>(
          std::move(ui_task_runner)),
      routes_(std::move(routes)) {}

MagicanSyncCycleReporter::~MagicanSyncCycleReporter() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(ui_sequence_checker_);
}

base::RepeatingClosure MagicanSyncCycleReporter::cycle_succeeded_closure() {
  return base::BindRepeating(&MagicanSyncCycleReporter::OnCycleSucceeded,
                             base::WrapRefCounted(this));
}

void MagicanSyncCycleReporter::OnCycleSucceeded() {
  base::AutoLock lock(lock_);
  const base::TimeTicks now = base::TimeTicks::Now();
  if (!last_report_.is_null() && now - last_report_ < kMinReportInterval) {
    return;
  }
  last_report_ = now;
  owning_task_runner()->PostTask(
      FROM_HERE, base::BindOnce(&MagicanSyncCycleReporter::ReportIfDue,
                                base::WrapRefCounted(this)));
}

void MagicanSyncCycleReporter::ReportIfDue() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(ui_sequence_checker_);
  // Decision (b) is this Mac's own engine, reached directly. On a pipe
  // route the request would ride the pipe credential to a different
  // Mac's engine; the reporter stays silent there.
  if (routes_->settings().route == SyncRoute::kPipe) {
    return;
  }
  base::Value::Dict body;
  // Advisory only: the engine ignores a client-reported time in the future
  // (its clock wins), and this browser shares that clock.
  body.Set("synced_at_ms", base::Time::Now().ToJavaTime());
  std::optional<std::string> json = base::WriteJson(body);
  if (!json) {
    return;
  }
  // Held, not dropped: StartHubRequest's contract cancels the load and
  // drops the callback when the handle dies (magican_sync_hub.h:39), so
  // an unkept handle would send nothing. The next report replaces it.
  // The response callback leaves ownership with the reporter.
  report_in_flight_ =
      StartHubRequest(routes_, "POST", kSyncCompletedPath, *std::move(json),
                      kReportTimeout, base::BindOnce([](HubResponse response) {
                        DVLOG_IF(1, response.rejected)
                            << "Magican sync-completed report dropped.";
                      }),
                      /*update_route_status=*/false);
}

}  // namespace magican::sync
