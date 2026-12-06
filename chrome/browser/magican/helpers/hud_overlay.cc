// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/hud_overlay.h"

#include <utility>

#include "base/synchronization/lock.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "chrome/browser/magican/helpers/supervisor.h"

namespace magican::helpers {
namespace {

constexpr base::TimeDelta kHudOverlayWait = base::Milliseconds(750);

}  // namespace

std::string OverlayMethod(const OverlayFrame& frame) {
  return frame.verb == OverlayFrame::Verb::kAcquire ? "surface.acquire"
                                                    : "surface.release";
}

base::DictValue OverlayRequestBody(const OverlayFrame& frame) {
  return base::DictValue().Set("label", "overlay").Set("lease", frame.lease);
}

HudOverlay::HudOverlay()
    : done_(base::WaitableEvent::ResetPolicy::MANUAL,
            base::WaitableEvent::InitialState::NOT_SIGNALED) {}

HudOverlay::~HudOverlay() = default;

void HudOverlay::SetServing(bool serving) {
  base::AutoLock lock(lock_);
  serving_ = serving;
}

void HudOverlay::Abandon() {
  base::AutoLock lock(lock_);
  serving_ = false;
  held_.clear();
  if (phase_ == Phase::kIdle || !pending_) {
    phase_ = Phase::kIdle;
    pending_.reset();
    return;
  }
  result_ok_ = false;
  result_generation_ = pending_->generation;
  phase_ = Phase::kIdle;
  pending_.reset();
  done_.Signal();
}

bool HudOverlay::WaitFor(uint64_t generation) {
  // A queued show that the worker has not taken is cancelled. A request
  // already on the socket gets one more wait so its result matches the
  // lease the helper kept.
  for (int waited = 0; waited < 2; ++waited) {
    done_.TimedWait(kHudOverlayWait);
    base::AutoLock lock(lock_);
    if (result_generation_ == generation && phase_ == Phase::kIdle) {
      return result_ok_;
    }
    if (phase_ == Phase::kQueued && pending_ &&
        pending_->generation == generation) {
      phase_ = Phase::kIdle;
      pending_.reset();
      return false;
    }
    if (phase_ != Phase::kInFlight || !pending_ ||
        pending_->generation != generation) {
      return false;
    }
  }
  return false;
}

bool HudOverlay::Acquire(base::RepeatingClosure wake) {
  uint64_t generation = 0;
  {
    base::AutoLock lock(lock_);
    if (!serving_) {
      return false;
    }
    if (phase_ == Phase::kIdle && !held_.empty()) {
      return true;
    }
    if (phase_ != Phase::kIdle) {
      return false;
    }
    done_.Reset();
    generation = ++generation_;
    pending_ =
        Pending{OverlayFrame::Verb::kAcquire,
                base::Uuid::GenerateRandomV4().AsLowercaseString(), generation};
    phase_ = Phase::kQueued;
  }
  if (wake) {
    wake.Run();
  }
  return WaitFor(generation);
}

void HudOverlay::Release(base::RepeatingClosure wake) {
  uint64_t generation = 0;
  {
    base::AutoLock lock(lock_);
    if (phase_ != Phase::kIdle) {
      return;
    }
    if (held_.empty()) {
      return;
    }
    if (!serving_) {
      held_.clear();
      return;
    }
    done_.Reset();
    generation = ++generation_;
    pending_ = Pending{OverlayFrame::Verb::kRelease, held_, generation};
    phase_ = Phase::kQueued;
  }
  if (wake) {
    wake.Run();
  }
  WaitFor(generation);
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
  base::AutoLock lock(lock_);
  if (phase_ != Phase::kInFlight || !pending_) {
    return;
  }
  const Pending done = *pending_;
  if (done.verb == OverlayFrame::Verb::kAcquire) {
    if (accepted) {
      held_ = done.lease;
    }
    result_ok_ = accepted;
  } else {
    if (accepted && held_ == done.lease) {
      held_.clear();
    }
    result_ok_ = accepted;
  }
  result_generation_ = done.generation;
  phase_ = Phase::kIdle;
  pending_.reset();
  done_.Signal();
}

std::string HudOverlay::held_lease() const {
  base::AutoLock lock(lock_);
  return held_;
}

bool AcquireHudOverlay() {
  Supervisor* supervisor = Supervisor::Get();
  return supervisor && supervisor->AcquireOverlay();
}

void ReleaseHudOverlay() {
  if (Supervisor* supervisor = Supervisor::Get()) {
    supervisor->ReleaseOverlay();
  }
}

}  // namespace magican::helpers
