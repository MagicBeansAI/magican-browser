// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_VIBEDEV_TAB_HISTORY_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_VIBEDEV_TAB_HISTORY_H_

#include <optional>
#include <string_view>

#include "ui/gfx/geometry/point.h"

class GURL;

namespace content {
class NavigationHandle;
class WebContents;
}  // namespace content

namespace magican::startup {

class WorkspaceWindowSession;

bool IsVibeDevProjectUrl(const GURL& url, std::string_view project);
GURL VibeDevProjectUrl(std::string_view project, std::string_view task);
// Apply the verified task and an optional explicit landing to a Studio URL.
GURL VibeDevStudioDestination(const GURL& studio,
                              std::string_view task,
                              bool show_preview,
                              std::string_view diff_request_id = {});
// Start from verified selectors so a previous tab URL cannot supply the
// project, task, drawer or nonce for an explicit terminal landing.
GURL VibeDevTerminalDestination(std::string_view project,
                                std::string_view task,
                                std::string_view terminal_thread,
                                std::string_view terminal_session);

// Call after the engine has verified the project in this workspace.
void BindVerifiedVibeDevTab(content::WebContents& contents,
                            const WorkspaceWindowSession& session,
                            std::string_view project);

// Called for the exact navigation returned by a docked Go command.
void TrackVibeDevGo(content::NavigationHandle& navigation,
                    const WorkspaceWindowSession& session,
                    std::optional<gfx::Point> mode_pill);

// A verified marker can survive an in-progress Go navigation.
bool IsVerifiedVibeDevTab(content::WebContents& contents,
                          const WorkspaceWindowSession& session,
                          std::string_view project);

bool IsVibeDevGoExcursion(content::WebContents& contents,
                          const WorkspaceWindowSession& session,
                          std::string_view project);

// Call after re-verifying the requested project and optional task. A
// project-only return uses normal browser history when its entry survives.
bool ReturnToVerifiedVibeDevTab(content::WebContents& contents,
                                const WorkspaceWindowSession& session,
                                std::string_view project,
                                std::string_view task,
                                bool show_preview = false,
                                std::string_view diff_request_id = {},
                                std::string_view terminal_thread = {},
                                std::string_view terminal_session = {});

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_VIBEDEV_TAB_HISTORY_H_
