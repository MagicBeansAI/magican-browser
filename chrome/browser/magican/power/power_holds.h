// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_POWER_POWER_HOLDS_H_
#define CHROME_BROWSER_MAGICAN_POWER_POWER_HOLDS_H_

#include <optional>

#include "services/device/public/mojom/wake_lock.mojom-shared.h"

namespace base {
class FilePath;
}

namespace magican::power {

// Desktop's two keep-awake assertions, held through the device service's
// WakeLock (PowerSaveBlocker on macOS).
enum class PowerHold {
  // general.prevent_sleep (commands.rs:1063-1073, main.rs:737-745): keeps
  // the display and the system from idle sleep.
  kPreventSleep,
  // A live voice session from the orb (orb_window.rs:3098-3110): keeps the
  // CPU and microphone work alive through idle and lock, and lets the
  // display sleep.
  kVoiceSession,
};

// kPreventDisplaySleep is IOPM NoDisplaySleep and kPreventAppSuspension is
// NoIdleSleep. Desktop's keepawake crate also asserted PreventSystemSleep,
// which the WakeLock service does not offer.
device::mojom::WakeLockType WakeLockTypeFor(PowerHold hold);

// UI thread. Idempotent. A hold that is set stays requested across a device
// service restart.
void SetPowerHold(PowerHold hold, bool held);

// Any thread: posts SetPowerHold to the UI thread.
void PostSetPowerHold(PowerHold hold, bool held);

// The hold general.prevent_sleep implies for `path`, or nullopt when the
// file cannot be read or parsed. A missing file is Desktop's default
// (true). A FIFO, another non-regular file, or a parent that is not a
// directory is nullopt, and the caller releases. The read never blocks.
std::optional<bool> PreventSleepHoldForConfigFile(const base::FilePath& path);

// UI thread, once, for the user's own browser. Applies general.prevent_sleep
// from magician.toml now and again every two seconds, whichever process
// wrote it (browser Settings, the settings socket or Desktop). The path is
// polled with a bounded non-blocking read, not watched: a macOS kqueue
// watch opens the path without O_NONBLOCK and can stall on a FIFO before
// the read. The hold is released whenever the file cannot be read or
// parsed.
void MaybeStartPreventSleep();

}  // namespace magican::power

#endif  // CHROME_BROWSER_MAGICAN_POWER_POWER_HOLDS_H_
