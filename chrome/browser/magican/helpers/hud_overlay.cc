// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/hud_overlay.h"

#include <utility>

#include "base/synchronization/lock.h"
#include "base/uuid.h"
#include "chrome/browser/magican/helpers/supervisor.h"

namespace magican::helpers {

std::string OverlayMethod(const OverlayFrame& frame) {
  return frame.verb == OverlayFrame::Verb::kAcquire ? "surface.acquire"
                                                    : "surface.release";
}

base::DictValue OverlayRequestBody(const OverlayFrame& frame) {
  return base::DictValue().Set("label", "overlay").Set("lease", frame.lease);
}

HudOverlay::HudOverlay() = default;

HudOverlay::~HudOverlay() {
  base::OnceCallback<void(bool)> done;
  {
    base::AutoLock lock(lock_);
    done = std::move(show_done_);
  }
  if (done) {
    std::move(done).Run(false);
  }
}

void HudOverlay::Deliver(scoped_refptr<base::SequencedTaskRunner> runner,
                         base::OnceCallback<void(bool)> done,
                         bool acquired) {
  if (!done) {
    return;
  }
  if (runner && !runner->RunsTasksInCurrentSequence()) {
    runner->PostTask(
        FROM_HERE, base::BindOnce([](base::OnceCallback<void(bool)> callback,
                                     bool ok) { std::move(callback).Run(ok); },
                                  std::move(done), acquired));
    return;
  }
  std::move(done).Run(acquired);
}

void HudOverlay::SetServing(bool serving) {
  base::AutoLock lock(lock_);
  serving_ = serving;
}

void HudOverlay::Abandon() {
  base::OnceCallback<void(bool)> cancelled;
  scoped_refptr<base::SequencedTaskRunner> runner;
  {
    base::AutoLock lock(lock_);
    serving_ = false;
    held_.clear();
    release_if_accepted_ = false;
    if (pending_ && pending_->verb == OverlayFrame::Verb::kAcquire &&
        (phase_ == Phase::kQueued || phase_ == Phase::kInFlight)) {
      cancelled = std::move(show_done_);
      runner = std::move(show_runner_);
    }
    phase_ = Phase::kIdle;
    pending_.reset();
  }
  Deliver(std::move(runner), std::move(cancelled), false);
}

void HudOverlay::Show(base::OnceCallback<void(bool)> done,
                      base::RepeatingClosure wake) {
  scoped_refptr<base::SequencedTaskRunner> caller;
  if (base::SequencedTaskRunner::HasCurrentDefault()) {
    caller = base::SequencedTaskRunner::GetCurrentDefault();
  }
  base::OnceCallback<void(bool)> immediate;
  bool immediate_ok = false;
  bool queued = false;
  {
    base::AutoLock lock(lock_);
    ++generation_;
    if (!serving_ || phase_ != Phase::kIdle) {
      immediate = std::move(done);
    } else if (!held_.empty()) {
      immediate = std::move(done);
      immediate_ok = true;
    } else {
      pending_ = Pending{OverlayFrame::Verb::kAcquire,
                         base::Uuid::GenerateRandomV4().AsLowercaseString(),
                         generation_};
      phase_ = Phase::kQueued;
      show_done_ = std::move(done);
      show_runner_ = std::move(caller);
      release_if_accepted_ = false;
      queued = true;
    }
  }
  if (queued && wake) {
    wake.Run();
  }
  Deliver(nullptr, std::move(immediate), immediate_ok);
}

void HudOverlay::Hide(base::RepeatingClosure wake) {
  base::OnceCallback<void(bool)> cancelled;
  scoped_refptr<base::SequencedTaskRunner> runner;
  bool queued = false;
  {
    base::AutoLock lock(lock_);
    ++generation_;
    if (phase_ == Phase::kQueued && pending_ &&
        pending_->verb == OverlayFrame::Verb::kAcquire) {
      cancelled = std::move(show_done_);
      runner = std::move(show_runner_);
      phase_ = Phase::kIdle;
      pending_.reset();
      release_if_accepted_ = false;
    } else if (phase_ == Phase::kInFlight && pending_ &&
               pending_->verb == OverlayFrame::Verb::kAcquire) {
      release_if_accepted_ = true;
    } else if (phase_ == Phase::kIdle && !held_.empty()) {
      if (!serving_) {
        held_.clear();
      } else {
        pending_ = Pending{OverlayFrame::Verb::kRelease, held_, generation_};
        phase_ = Phase::kQueued;
        queued = true;
      }
    }
  }
  if (queued && wake) {
    wake.Run();
  }
  Deliver(std::move(runner), std::move(cancelled), false);
}

std::optional<OverlayFrame> HudOverlay::Take() {
  base::AutoLock lock(lock_);
  if (phase_ != Phase::kQueued || !pending_) {
    return std::nullopt;
  }
  phase_ = Phase::kInFlight;
  return OverlayFrame{pending_->verb, pending_->lease};
}

void HudOverlay::Finish(bool accepted) {
  base::OnceCallback<void(bool)> done;
  scoped_refptr<base::SequencedTaskRunner> runner;
  bool report = false;
  bool report_ok = false;
  {
    base::AutoLock lock(lock_);
    if (phase_ != Phase::kInFlight || !pending_) {
      return;
    }
    const Pending finished = *pending_;
    phase_ = Phase::kIdle;
    pending_.reset();
    if (finished.verb == OverlayFrame::Verb::kAcquire) {
      done = std::move(show_done_);
      runner = std::move(show_runner_);
      report = true;
      const bool release_late = std::exchange(release_if_accepted_, false);
      if (accepted && release_late) {
        // Hide won while this acquire was on the socket. The show
        // callback stays false. The accepted lease stays held until that
        // release settles, so a refused release is retried on this lease.
        if (serving_) {
          held_ = finished.lease;
          ++generation_;
          pending_ = Pending{OverlayFrame::Verb::kRelease, finished.lease,
                             generation_};
          phase_ = Phase::kQueued;
        }
      } else if (accepted) {
        held_ = finished.lease;
        report_ok = true;
      }
    } else if (accepted && held_ == finished.lease) {
      held_.clear();
    }
  }
  if (report) {
    Deliver(std::move(runner), std::move(done), report_ok);
  }
}

std::string HudOverlay::held_lease() const {
  base::AutoLock lock(lock_);
  return held_;
}

void ShowHudOverlay(base::OnceCallback<void(bool)> done) {
  if (Supervisor* supervisor = Supervisor::Get()) {
    supervisor->ShowOverlay(std::move(done));
    return;
  }
  if (done) {
    std::move(done).Run(false);
  }
}

void HideHudOverlay() {
  if (Supervisor* supervisor = Supervisor::Get()) {
    supervisor->HideOverlay();
  }
}

}  // namespace magican::helpers
