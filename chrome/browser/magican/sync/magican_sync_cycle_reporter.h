// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_CYCLE_REPORTER_H_
#define CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_CYCLE_REPORTER_H_

#include <memory>

#include "base/functional/callback_forward.h"
#include "base/memory/ref_counted_delete_on_sequence.h"
#include "base/memory/scoped_refptr.h"
#include "base/sequence_checker.h"
#include "base/synchronization/lock.h"
#include "base/task/sequenced_task_runner.h"
#include "base/thread_annotations.h"
#include "base/time/time.h"
#include "chrome/browser/magican/sync/magican_sync_hub.h"

namespace magican::sync {

class MagicanSyncRoutes;

// Records a completed sync cycle on this Mac's own engine: it posts
// POST /api/magician/v2/devices/sync-completed through the profile's hub
// routes, whose Authorization is the runtime token the engine's
// direct-loopback branch resolves to the host Mac's Desktop device record
// (decision (b) of 14 Dec: no pairing credential lives in the browser).
// Best effort, debounced: a cycle's exchanges complete within seconds of
// each other and collapse into one report per kMinReportInterval, and a
// failed report is dropped without retry. Nothing here blocks or pauses
// sync: the transport only runs cycle_succeeded_closure() from its Post()
// success tail, and the report itself runs on the UI sequence through the
// hub's StartHubRequest with update_route_status false. Only a local
// route is reported: decision (b) is this Mac's own engine, reached
// directly; a pipe route would deliver the report to a different Mac's
// engine under the pipe credential, so the reporter stays silent there.
// The hub request's handle is held until the next report replaces it:
// destroying the handle cancels the load and drops the callback
// (magican_sync_hub.h:39), so an unkept handle would send nothing.
// The reporter is destroyed on UI even when the transport releases the
// final reference on the sync sequence.
class MagicanSyncCycleReporter
    : public base::RefCountedDeleteOnSequence<MagicanSyncCycleReporter> {
 public:
  // `routes` is thread-safe where the reporter uses it; `ui_task_runner` is
  // the creation sequence's runner (the profile's UI sequence).
  MagicanSyncCycleReporter(
      scoped_refptr<MagicanSyncRoutes> routes,
      scoped_refptr<base::SequencedTaskRunner> ui_task_runner);

  MagicanSyncCycleReporter(const MagicanSyncCycleReporter&) = delete;
  MagicanSyncCycleReporter& operator=(const MagicanSyncCycleReporter&) = delete;

  // The closure the sync transport holds on its Post() success tail. Its
  // bound state carries its own reference to this reporter, so the transport
  // needs no lifetime coupling beyond the closure.
  base::RepeatingClosure cycle_succeeded_closure();

 private:
  friend class base::RefCountedDeleteOnSequence<MagicanSyncCycleReporter>;
  friend class base::DeleteHelper<MagicanSyncCycleReporter>;
  ~MagicanSyncCycleReporter();

  // Any sequence (the sync engine's Post tail).
  void OnCycleSucceeded();
  // The UI sequence.
  void ReportIfDue();

  const scoped_refptr<MagicanSyncRoutes> routes_;
  // The report's hub request, held so it is not cancelled mid-flight
  // (magican_sync_hub.h:39). UI sequence only; replaced by the next
  // report, never reset inside the response callback.
  std::unique_ptr<HubRequest> report_in_flight_;

  // Guards last_report_: OnCycleSucceeded() runs on the sync engine's
  // sequence while the report runs on the UI sequence.
  base::Lock lock_;
  base::TimeTicks last_report_ GUARDED_BY(lock_);

  SEQUENCE_CHECKER(ui_sequence_checker_);
};

// The engine's device route the reporter posts to; also the one exact path
// MagicanSyncRoutes' allowlist admits outside /api/magician/v2/browser-sync/.
extern const char kSyncCompletedPath[];

}  // namespace magican::sync

#endif  // CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_CYCLE_REPORTER_H_
