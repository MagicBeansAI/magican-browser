// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/desktop_retire/desktop_retire_service.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/apple/bundle_locations.h"
#include "base/command_line.h"
#include "base/environment.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/logging.h"
#include "base/memory/ref_counted.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "chrome/browser/magican/desktop_retire/retire_mac.h"
#include "chrome/browser/magican/desktop_retire/retire_plan.h"
#include "chrome/browser/magican/desktop_retire/retire_runner.h"
#include "chrome/browser/magican/host/token_files.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/common/magican_features.h"

namespace magican::desktop_retire {
namespace {

// The dialog waits for the first windows, so it does not race session
// restore for focus.
constexpr base::TimeDelta kDialogDelay = base::Seconds(3);
// The owner-gated services never wait longer than this for the first pass.
constexpr base::TimeDelta kStartFallback = base::Seconds(10);

// Writes that rollback depends on finish before the browser exits.
constexpr base::TaskTraits kRetireTraits = {
    base::MayBlock(), base::TaskPriority::USER_VISIBLE,
    base::TaskShutdownBehavior::BLOCK_SHUTDOWN};

constexpr char kQuitMarkerVar[] = "MAGICIAN_DESKTOP_QUIT_MARKER";

// The services start once, whichever of the first pass and the fallback
// comes first. UI thread only.
using StartHolder = base::RefCountedData<base::OnceClosure>;

void RunStartOnce(scoped_refptr<StartHolder> holder) {
  if (holder->data) {
    std::move(holder->data).Run();
  }
}

struct FirstPass {
  RetirePaths paths;
  Footprint footprint;
  RetirePlan plan;
  PromptDecision ask = PromptDecision::kNever;
  bool rollback = false;
  RunResult result;
};

RetirePaths CurrentPaths() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  return RetirePathsFor(
      runtime::HomeDirectory(), host::ResolveGatewayRuntimeRoot(),
      base::apple::OuterBundlePath(), env->GetVar(kQuitMarkerVar));
}

FirstPass RunFirstPass(BundleProbe probe, bool rollback) {
  FirstPass pass;
  pass.rollback = rollback;
  pass.paths = CurrentPaths();
  if (pass.paths.home.empty()) {
    return pass;
  }
  MacRetireOs os;
  if (rollback) {
    pass.result = RunRollback(pass.paths, os);
    return pass;
  }
  pass.footprint = CollectFootprint(probe, pass.paths, os);
  WriteRelaunchGuard(pass.footprint, pass.paths);
  RetirePlan plan = PlanRetirement(pass.footprint);
  if (plan.needs_consent) {
    pass.plan = std::move(plan);
    pass.ask = ShouldAsk(pass.footprint.record, base::Time::Now());
    return pass;
  }
  // Nothing signed of Desktop is left: missing owner markers silently. With
  // a notice for unverified copies (kReportUnverified), the run waits until
  // the notice has been shown, so the markers follow it and the copies are
  // recorded as named only once they were (Fable r3 notes).
  if (!plan.Has(Step::kReportUnverified)) {
    pass.result =
        RunRetirement(plan, pass.footprint, pass.paths, os, base::Time::Now());
  }
  pass.plan = std::move(plan);
  return pass;
}

// Runs a plan off the UI thread: after the dialog, or after the notice.
RunResult RunConsented(RetirePlan plan,
                       Footprint footprint,
                       RetirePaths paths) {
  MacRetireOs os;
  return RunRetirement(plan, footprint, paths, os, base::Time::Now());
}

void OnConsentedRun(base::RepeatingClosure restart, RunResult result) {
  if (!result.failures.empty()) {
    ShowRetireNotice(result.record_failed ? "Magican couldn't save its changes"
                     : result.aborted     ? "The old Magican is still running"
                                      : "Some of the old Magican is still here",
                     result.failures);
  }
  if (result.restart_browser && !result.aborted) {
    restart.Run();
  }
}

void OnSilentRun(RunResult result) {
  if (!result.failures.empty()) {
    LOG(WARNING) << "Magican: " << result.failures.size()
                 << " owner handover step(s) did not complete";
  }
}

void NotifyThenRun(scoped_refptr<base::SequencedTaskRunner> runner,
                   FirstPass pass) {
  ShowUnverifiedNotice(UnverifiedNoticeFor(pass.plan));
  runner->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(&RunConsented, std::move(pass.plan),
                     std::move(pass.footprint), std::move(pass.paths)),
      base::BindOnce(&OnSilentRun));
}

void AskAndRun(scoped_refptr<base::SequencedTaskRunner> runner,
               base::RepeatingClosure restart,
               FirstPass pass) {
  if (!ShowConsentDialog(
          ConsentContentFor(pass.plan, pass.footprint.running))) {
    runner->PostTask(FROM_HERE,
                     base::BindOnce(base::IgnoreResult(&RecordDeclined),
                                    std::move(pass.footprint.record),
                                    std::move(pass.paths), base::Time::Now()));
    return;
  }
  runner->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(&RunConsented, std::move(pass.plan),
                     std::move(pass.footprint), std::move(pass.paths)),
      base::BindOnce(&OnConsentedRun, std::move(restart)));
}

void OnFirstPass(scoped_refptr<StartHolder> start,
                 scoped_refptr<base::SequencedTaskRunner> runner,
                 base::RepeatingClosure restart,
                 FirstPass pass) {
  RunStartOnce(std::move(start));
  if (pass.rollback) {
    if (!pass.result.failures.empty()) {
      ShowRetireNotice(pass.result.record_failed
                           ? "Magican couldn't save its changes"
                           : "The old Magican was only partly restored",
                       pass.result.failures);
    } else if (pass.result.rolled_back) {
      // Nothing starts the old app here (Fable r1 #1): say how it starts.
      ShowRestoredNotice();
    }
    if (pass.result.restart_browser) {
      restart.Run();
    }
    return;
  }
  if (!pass.result.failures.empty()) {
    // A silent run shows nothing; these are for the log, names only.
    LOG(WARNING) << "Magican: " << pass.result.failures.size()
                 << " owner handover step(s) did not complete";
  }
  if (!pass.plan.needs_consent) {
    if (pass.plan.Has(Step::kReportUnverified)) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE,
          base::BindOnce(&NotifyThenRun, std::move(runner), std::move(pass)),
          kDialogDelay);
    }
    return;
  }
  if (pass.ask != PromptDecision::kAsk) {
    return;
  }
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE,
      base::BindOnce(&AskAndRun, std::move(runner), std::move(restart),
                     std::move(pass)),
      kDialogDelay);
}

}  // namespace

void MaybeStart(base::OnceClosure start_owned_services,
                base::RepeatingClosure restart) {
  const base::CommandLine& command_line =
      *base::CommandLine::ForCurrentProcess();
  const bool rollback = command_line.HasSwitch(kRestoreDesktopSwitch);
  // Off until the cutover (P2-12 and the signed checkpoint): then nothing of
  // Desktop is read, changed or asked about, and no owner marker is written.
  // A rollback is never gated, so a cutover can always be undone.
  if (command_line.HasSwitch(kKeepDesktopSwitch) ||
      (!rollback && !base::FeatureList::IsEnabled(
                        chrome::features::kMagicanRetireDesktop))) {
    std::move(start_owned_services).Run();
    return;
  }
  auto start =
      base::MakeRefCounted<StartHolder>(std::move(start_owned_services));
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, base::BindOnce(&RunStartOnce, start), kStartFallback);
  scoped_refptr<base::SequencedTaskRunner> runner =
      base::ThreadPool::CreateSequencedTaskRunner(kRetireTraits);
  runner->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&RunFirstPass, ProbeDesktopApps(), rollback),
      base::BindOnce(&OnFirstPass, std::move(start), runner,
                     std::move(restart)));
}

}  // namespace magican::desktop_retire
