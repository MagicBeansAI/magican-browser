// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_UI_VIBEDEV_PROJECT_TABS_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_UI_VIBEDEV_PROJECT_TABS_H_

#include <stddef.h>

#include <optional>
#include <string_view>

#include "base/containers/span.h"

class BrowserWindowInterface;
class Profile;

namespace magican::startup {
class WorkspaceWindowSession;
}

namespace magican {

bool IsVibeDevSelector(std::string_view value);

// One open workspace window, listed most recently active first.
struct VibeDevStudioWindowRank {
  // 0 none, 1 an address, 2 a pinned address, 3 a verified project tab.
  int project = 0;
  // Visible and not minimized.
  bool on_screen = false;
};

// The Mac panel floats over every app, so its Open in studio has no tab of
// its own. A window that already holds the project wins, best match first.
// Then the front on-screen window, then the most recent hidden or minimized
// one. std::nullopt when there is no workspace window.
std::optional<size_t> PickVibeDevStudioWindow(
    base::span<const VibeDevStudioWindowRank> windows);

// UI sequence. The normal workspace window of `profile` that should own the
// panel's Open in studio for `project_id`, minimized windows included.
// OpenVibeDevProjectTab shows and activates it.
BrowserWindowInterface* FindVibeDevStudioWindow(Profile& profile,
                                                std::string_view project_id);

// Blocking. The caller supplies verified native custody and a canonical
// project ID. Approval is scoped to this session and the ID in the response.
bool CanOpenVibeDevProject(const startup::WorkspaceWindowSession& session,
                           std::string_view project_id,
                           std::string_view task_id);

// UI sequence. Call only after membership verification, with the original
// workspace session still attached to the invoking window.
bool OpenVibeDevProjectTab(BrowserWindowInterface& source,
                           const startup::WorkspaceWindowSession& session,
                           std::string_view project_id,
                           std::string_view task_id);

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_UI_VIBEDEV_PROJECT_TABS_H_
