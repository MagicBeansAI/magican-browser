// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/power/power_holds.h"

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <utility>

#include "base/files/file_path.h"
#include "base/files/file_path_watcher.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/threading/sequence_bound.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "content/public/browser/browser_task_traits.h"
#include "content/public/browser/browser_thread.h"
#include "content/public/browser/device_service.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "services/device/public/mojom/wake_lock.mojom.h"
#include "services/device/public/mojom/wake_lock_provider.mojom.h"

namespace magican::power {
namespace {

const char* Description(PowerHold hold) {
  switch (hold) {
    case PowerHold::kPreventSleep:
      return "Magican: prevent sleep";
    case PowerHold::kVoiceSession:
      return "Magican: voice session";
  }
}

// UI thread only. Never destroyed: the device service drops every wake lock
// when the browser process exits.
class Holds {
 public:
  void Set(PowerHold hold, bool held) {
    DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
    Slot& slot = slots_[static_cast<size_t>(hold)];
    if (slot.held == held) {
      return;
    }
    slot.held = held;
    if (held) {
      if (!slot.lock.is_bound()) {
        Bind(hold);
      }
      slot.lock->RequestWakeLock();
    } else if (slot.lock.is_bound()) {
      slot.lock->CancelWakeLock();
    }
  }

 private:
  struct Slot {
    mojo::Remote<device::mojom::WakeLock> lock;
    bool held = false;
  };

  void Bind(PowerHold hold) {
    Slot& slot = slots_[static_cast<size_t>(hold)];
    mojo::Remote<device::mojom::WakeLockProvider> provider;
    content::GetDeviceService().BindWakeLockProvider(
        provider.BindNewPipeAndPassReceiver());
    provider->GetWakeLockWithoutContext(
        WakeLockTypeFor(hold), device::mojom::WakeLockReason::kOther,
        Description(hold), slot.lock.BindNewPipeAndPassReceiver());
    slot.lock.set_disconnect_handler(
        base::BindOnce(&Holds::OnDisconnect, base::Unretained(this), hold));
  }

  // The device service restarted. Request a held lock again from the new
  // instance.
  void OnDisconnect(PowerHold hold) {
    Slot& slot = slots_[static_cast<size_t>(hold)];
    slot.lock.reset();
    if (slot.held) {
      Bind(hold);
      slot.lock->RequestWakeLock();
    }
  }

  std::array<Slot, 2> slots_;
};

Holds& GetHolds() {
  static base::NoDestructor<Holds> holds;
  return *holds;
}

constexpr auto kInitialWatchRetry = base::Seconds(1);
constexpr auto kMaxWatchRetry = base::Minutes(1);
// A backstop for an event the watcher never delivers.
constexpr auto kRereadInterval = base::Minutes(1);

// Lives on its own blocking sequence. It holds the lock only while it can
// both read the file and watch it: every event, every watcher error and
// every periodic re-read reads the file again, and any failure releases the
// lock. Only changes of the effective value are posted.
class PreventSleepWatcher {
 public:
  PreventSleepWatcher() = default;

  void Start() {
    const base::FilePath home = base::GetHomeDir();
    if (!home.IsAbsolute()) {
      return;
    }
    path_ = settings::ConfigPathForHome(home, "macos");
    if (path_.empty()) {
      return;
    }
    Watch();
  }

 private:
  // Register before reading, so a save between the two is never missed.
  // The settings writers replace the file by rename; the watcher follows the
  // path, not the old inode.
  void Watch() {
    watcher_ = std::make_unique<base::FilePathWatcher>();
    if (!watcher_->Watch(path_, base::FilePathWatcher::Type::kNonRecursive,
                         base::BindRepeating(&PreventSleepWatcher::OnChanged,
                                             weak_factory_.GetWeakPtr()))) {
      Lost();
      return;
    }
    retry_delay_ = kInitialWatchRetry;
    reread_.Start(FROM_HERE, kRereadInterval,
                  base::BindRepeating(&PreventSleepWatcher::Apply,
                                      weak_factory_.GetWeakPtr()));
    Apply();
  }

  void OnChanged(const base::FilePath&, bool error) {
    if (error) {
      // macOS cancels the subscription after reporting an error (including
      // an event overflow): watch again with a fresh watcher. Release now;
      // replace the watcher outside its own callback.
      Post(false);
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce(&PreventSleepWatcher::Lost,
                                    weak_factory_.GetWeakPtr()));
      return;
    }
    Apply();
  }

  // Unwatched, a later save could not be followed: release now, and retry
  // with backoff. The retry reads the file again once it is watching.
  void Lost() {
    watcher_.reset();
    reread_.Stop();
    Post(false);
    if (retry_pending_) {
      return;
    }
    retry_pending_ = true;
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(&PreventSleepWatcher::Retry, weak_factory_.GetWeakPtr()),
        retry_delay_);
    retry_delay_ = std::min(retry_delay_ * 2, kMaxWatchRetry);
  }

  void Retry() {
    retry_pending_ = false;
    Watch();
  }

  void Apply() {
    const auto document = settings::ReadConfigFile(path_);
    const std::optional<bool> prevent =
        document.has_value() ? settings::ReadPreventSleep(*document)
                             : std::nullopt;
    // An unreadable, oversize, non-regular or malformed file releases.
    Post(prevent.value_or(false));
  }

  void Post(bool held) {
    if (applied_ == held) {
      return;
    }
    applied_ = held;
    PostSetPowerHold(PowerHold::kPreventSleep, held);
  }

  base::FilePath path_;
  std::unique_ptr<base::FilePathWatcher> watcher_;
  base::RepeatingTimer reread_;
  base::TimeDelta retry_delay_ = kInitialWatchRetry;
  bool retry_pending_ = false;
  std::optional<bool> applied_;
  base::WeakPtrFactory<PreventSleepWatcher> weak_factory_{this};
};

}  // namespace

device::mojom::WakeLockType WakeLockTypeFor(PowerHold hold) {
  switch (hold) {
    case PowerHold::kPreventSleep:
      return device::mojom::WakeLockType::kPreventDisplaySleep;
    case PowerHold::kVoiceSession:
      return device::mojom::WakeLockType::kPreventAppSuspension;
  }
}

void SetPowerHold(PowerHold hold, bool held) {
  GetHolds().Set(hold, held);
}

void PostSetPowerHold(PowerHold hold, bool held) {
  content::GetUIThreadTaskRunner({})->PostTask(
      FROM_HERE, base::BindOnce(&SetPowerHold, hold, held));
}

void MaybeStartPreventSleep() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  static base::NoDestructor<base::SequenceBound<PreventSleepWatcher>> watcher;
  if (!watcher->is_null()) {
    return;
  }
  *watcher = base::SequenceBound<PreventSleepWatcher>(
      base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
           base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN}));
  watcher->AsyncCall(&PreventSleepWatcher::Start);
}

}  // namespace magican::power
