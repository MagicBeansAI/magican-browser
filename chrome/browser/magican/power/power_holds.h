// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_POWER_POWER_HOLDS_H_
#define CHROME_BROWSER_MAGICAN_POWER_POWER_HOLDS_H_

#include "services/device/public/mojom/wake_lock.mojom-shared.h"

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

// UI thread, once, for the user's own browser. Applies general.prevent_sleep
// from magician.toml now and again whenever the file changes, whichever
// process wrote it (browser Settings, the settings socket or Desktop). The
// file is watched before it is read, re-read on every event and once a
// minute, and the hold is released whenever the file cannot be read or
// parsed or the watch fails (the watch is then retried with backoff).
void MaybeStartPreventSleep();

}  // namespace magican::power

#endif  // CHROME_BROWSER_MAGICAN_POWER_POWER_HOLDS_H_
