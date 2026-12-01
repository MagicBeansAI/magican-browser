// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_OWNER_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_OWNER_H_

#include <sys/mount.h>

#include <string_view>

#include "base/files/file_path.h"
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

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_OWNER_H_
