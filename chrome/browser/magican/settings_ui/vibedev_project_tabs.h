// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_UI_VIBEDEV_PROJECT_TABS_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_UI_VIBEDEV_PROJECT_TABS_H_

#include <string_view>

class BrowserWindowInterface;
class GURL;

namespace magican::startup {
class WorkspaceWindowSession;
}

namespace magican {

bool IsVibeDevSelector(std::string_view value);

// Blocking. The caller supplies verified native custody and a canonical
// project ID. Approval is scoped to this session and the ID in the response.
bool CanOpenVibeDevProject(const startup::WorkspaceWindowSession& session,
                           std::string_view project_id,
                           std::string_view task_id);

// Blocking. Returns an empty URL unless the engine reports a ready local
// preview for this project under the original workspace session.
GURL ReadVibeDevLocalPreview(const startup::WorkspaceWindowSession& session,
                            std::string_view project_id);

// UI sequence. Call only after membership verification, with the original
// workspace session still attached to the invoking window.
bool OpenVibeDevProjectTab(BrowserWindowInterface& source,
                           const startup::WorkspaceWindowSession& session,
                           std::string_view project_id,
                           std::string_view task_id);

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_UI_VIBEDEV_PROJECT_TABS_H_
