// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/power/power_holds.h"

#include <array>
#include <optional>
#include <utility>

#include "base/files/file_path.h"
#include "base/files/file_path_watcher.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/no_destructor.h"
#include "base/task/thread_pool.h"
#include "base/threading/sequence_bound.h"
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

// Lives on its own blocking sequence. Posts only changes of the effective
// value, so a rewrite of another field never touches the hold.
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
    // The settings writers replace the file by rename. The watcher follows
    // the path, not the old inode.
    watcher_.Watch(path_, base::FilePathWatcher::Type::kNonRecursive,
                   base::BindRepeating(&PreventSleepWatcher::OnChanged,
                                       base::Unretained(this)));
  }

 private:
  void OnChanged(const base::FilePath&, bool) { Apply(); }

  void Apply() {
    const auto document = settings::ReadConfigFile(path_);
    if (!document.has_value()) {
      return;
    }
    const std::optional<bool> prevent = settings::ReadPreventSleep(*document);
    if (!prevent || prevent == applied_) {
      return;
    }
    applied_ = prevent;
    PostSetPowerHold(PowerHold::kPreventSleep, *prevent);
  }

  base::FilePath path_;
  base::FilePathWatcher watcher_;
  std::optional<bool> applied_;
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
