// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_HUD_OVERLAY_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_HUD_OVERLAY_H_

#include <stdint.h>

#include <optional>
#include <string>

#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/synchronization/lock.h"
#include "base/task/sequenced_task_runner.h"
#include "base/thread_annotations.h"
#include "base/values.h"

namespace magican::helpers {

class Supervisor;

// One show or hide of the signed HUD. The lease is a surface lease.
// It is not the voice lease.
struct OverlayFrame {
  enum class Verb { kAcquire, kRelease };
  Verb verb = Verb::kAcquire;
  std::string lease;
};

// `surface.acquire` or `surface.release` for label `overlay`.
std::string OverlayMethod(const OverlayFrame& frame);
base::DictValue OverlayRequestBody(const OverlayFrame& frame);

// The browser UI posts one show or hide. The helper worker sends it.
// Ordinary launch never posts. A second show while the window is held
// keeps that lease and does not send another acquire.
//
// G2's U1 HudSession::Present calls ShowHudOverlay. Hide calls
// HideHudOverlay. Neither call waits on the browser UI thread. The
// show-time label is `overlay`. A later acquire that lands after Hide
// is released before the browser records the window as held.
class HudOverlay : public base::RefCountedThreadSafe<HudOverlay> {
 public:
  HudOverlay();

  // Worker. False while the attempt is starting, stopped, or headless.
  void SetServing(bool serving);
  // Drops a held lease when the attempt ends. A waiting show runs false.
  // A release is not left behind: the helper connection is dropping.
  void Abandon();

  // UI sequence. `wake` runs after a request is queued so the worker
  // leaves its receive. `done` runs true when this generation holds the
  // window. It runs on the sequence that called Show when that sequence
  // has a task runner, and inline otherwise.
  void Show(base::OnceCallback<void(bool)> done, base::RepeatingClosure wake);
  void Hide(base::RepeatingClosure wake);

  // Worker. nullopt when the UI has nothing queued.
  std::optional<OverlayFrame> Take();
  void Finish(bool accepted);

  std::string held_lease() const;

 private:
  friend class base::RefCountedThreadSafe<HudOverlay>;
  ~HudOverlay();

  enum class Phase { kIdle, kQueued, kInFlight };

  struct Pending {
    OverlayFrame::Verb verb = OverlayFrame::Verb::kAcquire;
    std::string lease;
    uint64_t generation = 0;
  };

  void Deliver(scoped_refptr<base::SequencedTaskRunner> runner,
               base::OnceCallback<void(bool)> done,
               bool acquired);

  mutable base::Lock lock_;
  bool serving_ GUARDED_BY(lock_) = false;
  Phase phase_ GUARDED_BY(lock_) = Phase::kIdle;
  std::optional<Pending> pending_ GUARDED_BY(lock_);
  std::string held_ GUARDED_BY(lock_);
  uint64_t generation_ GUARDED_BY(lock_) = 0;
  bool release_if_accepted_ GUARDED_BY(lock_) = false;
  base::OnceCallback<void(bool)> show_done_ GUARDED_BY(lock_);
  scoped_refptr<base::SequencedTaskRunner> show_runner_ GUARDED_BY(lock_);
};

// What G2's U1 HudSession calls. Present passes `done` and does not wait.
// Hide does not wait. False when this process has no serving helper
// attempt, or the helper refused the window.
void ShowHudOverlay(base::OnceCallback<void(bool)> done);
void HideHudOverlay();

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_HUD_OVERLAY_H_
