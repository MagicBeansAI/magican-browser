// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/power/power_holds.h"

#include <array>
#include <optional>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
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

// Two seconds, not the old one-minute backstop. There is no event watch
// behind this timer, so a minute would leave the display held after the
// setting turned off.
constexpr auto kRereadInterval = base::Seconds(2);

// Lives on its own blocking sequence. The config path is polled, not
// watched: macOS kqueue opens each component with O_EVTONLY and without
// O_NONBLOCK, so a FIFO at the path stalls Watch() before the hardened
// read, and a stalled task blocks shutdown (X1 r2 I3). Each tick is one
// bounded non-blocking read. A failure releases. Only a changed value is
// posted.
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
    Apply();
    reread_.Start(FROM_HERE, kRereadInterval,
                  base::BindRepeating(&PreventSleepWatcher::Apply,
                                      weak_factory_.GetWeakPtr()));
  }

 private:
  void Apply() {
    // An unreadable, oversize, non-regular or malformed file releases.
    Post(PreventSleepHoldForConfigFile(path_).value_or(false));
  }

  void Post(bool held) {
    if (applied_ == held) {
      return;
    }
    applied_ = held;
    PostSetPowerHold(PowerHold::kPreventSleep, held);
  }

  base::FilePath path_;
  base::RepeatingTimer reread_;
  std::optional<bool> applied_;
  base::WeakPtrFactory<PreventSleepWatcher> weak_factory_{this};
};

}  // namespace

std::optional<bool> PreventSleepHoldForConfigFile(const base::FilePath& path) {
  const auto document = settings::ReadConfigFile(path);
  if (!document.has_value()) {
    return std::nullopt;
  }
  return settings::ReadPreventSleep(*document);
}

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
  // Each tick is a bounded non-blocking read, so a task that has started
  // finishes and shutdown can proceed. SKIP_ON_SHUTDOWN drops a tick that
  // has not started.
  *watcher = base::SequenceBound<PreventSleepWatcher>(
      base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
           base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN}));
  watcher->AsyncCall(&PreventSleepWatcher::Start);
}

}  // namespace magican::power
