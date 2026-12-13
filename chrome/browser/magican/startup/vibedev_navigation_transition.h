// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_VIBEDEV_NAVIGATION_TRANSITION_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_VIBEDEV_NAVIGATION_TRANSITION_H_

#include <optional>

#include "ui/gfx/geometry/point.h"

namespace content {
class NavigationHandle;
}

namespace magican::startup {

class WorkspaceWindowSession;

// Called after tab history admits a current-tab Go from the verified Studio.
void MaybeStartVibeDevNavigationTransition(
    content::NavigationHandle& navigation,
    const WorkspaceWindowSession& session,
    std::optional<gfx::Point> mode_pill);

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_VIBEDEV_NAVIGATION_TRANSITION_H_
