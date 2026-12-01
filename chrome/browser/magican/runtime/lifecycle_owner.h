// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_OWNER_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_OWNER_H_

#include <sys/mount.h>

#include <string_view>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/functional/function_ref.h"

namespace magican::runtime {

// The operator-set marker that hands the runtime lifecycle (LaunchAgent,
// container, relay, setup, uninstall) to the browser. No code writes it.
// <support>/run/runtime-lifecycle.owner, one line `browser`.
inline constexpr char kLifecycleOwnerMarker[] = "runtime-lifecycle.owner";

// True for `browser`, optionally followed by one LF or CRLF. Nothing else.
bool MarkerNamesBrowser(std::string_view contents);

// Reads the marker under `support_dir`. False unless `run` is a directory and
// the marker a regular file, both owned by this user without group or other
// write, neither reached through a symlink, neither on a volume that ignores
// ownership, and the marker names the browser. Blocking.
bool BrowserOwnsRuntimeLifecycle(
    const base::FilePath& support_dir,
    base::FunctionRef<int(int, struct statfs*)> stat_volume = &fstatfs);

// One container host relay per user (self r1 m3): the relaying browser
// holds an exclusive flock on <support>/run/host-relay.lock. Another
// browser process of the same user (a second instance with its own
// --user-data-dir, or a test browser) finds it held and does not relay.
inline constexpr char kHostRelayLock[] = "host-relay.lock";

enum class RelayLockResult {
  kTaken,
  // Another process holds the lock.
  kHeldElsewhere,
  // The run directory or the lock file failed a check, or flock failed.
  kRefused,
};

// What flock(LOCK_EX | LOCK_NB) answered: its result and errno.
RelayLockResult RelayLockResultFor(int flock_result, int flock_errno);

// The relay runs only in the owner (D3) that holds the lock.
bool ShouldRelay(bool browser_owns_lifecycle, RelayLockResult lock);

// Opens the lock under `support_dir`, creating it 0600, with the owner
// marker's checks: `run` and the lock owned by this user without group or
// other write, neither a symlink, neither on a volume that ignores
// ownership, and the lock a regular file. Then takes an exclusive
// non-blocking flock. On kTaken, `*lock` holds it until it is closed. The fd
// is close-on-exec, so no child inherits the lock. Blocking.
RelayLockResult TakeHostRelayLock(
    const base::FilePath& support_dir,
    base::ScopedFD* lock,
    base::FunctionRef<int(int, struct statfs*)> stat_volume = &fstatfs);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_OWNER_H_
