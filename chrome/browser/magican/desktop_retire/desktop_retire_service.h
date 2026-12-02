// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_DESKTOP_RETIRE_DESKTOP_RETIRE_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_DESKTOP_RETIRE_DESKTOP_RETIRE_SERVICE_H_

#include "base/functional/callback_forward.h"

namespace magican::desktop_retire {

// macOS, once, from ChromeBrowserMainParts::PostBrowserStart on the UI
// thread. The first pass (blocking, on its own sequence) finds what is left
// of the Tauri Desktop and, when nothing is, writes the missing owner
// markers. `start_owned_services` then runs: the services that read their
// owner marker only when they start (the :3017 host gateway and the
// container host relay). It runs exactly once, also when retirement is
// skipped (--magican-keep-desktop) or the first pass is slow (after 10 s).
// When Desktop is still here, the consent dialog follows; on Replace, the
// retirement runs and `restart` relaunches the browser if ownership moved.
// --magican-restore-desktop runs the rollback instead. Without
// chrome::features::kMagicanRetireDesktop (off by default until the
// cutover) only the rollback runs; otherwise the services start at once.
void MaybeStart(base::OnceClosure start_owned_services,
                base::RepeatingClosure restart);

}  // namespace magican::desktop_retire

#endif  // CHROME_BROWSER_MAGICAN_DESKTOP_RETIRE_DESKTOP_RETIRE_SERVICE_H_
