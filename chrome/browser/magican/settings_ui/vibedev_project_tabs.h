// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_UI_VIBEDEV_PROJECT_TABS_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_UI_VIBEDEV_PROJECT_TABS_H_

#include <stddef.h>
#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/containers/span.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "url/gurl.h"

class BrowserWindowInterface;
class Profile;

namespace magican::startup {
struct Scope;
struct WorkspaceRoster;
class WorkspaceWindowSession;
}

namespace magican {

bool IsVibeDevSelector(std::string_view value);
bool IsVibeDevDiffRequestId(std::string_view value);

// True when `session` addresses exactly `scope`: the same signed-in
// principal and the same workspace. An empty scope matches nothing.
bool IsInVibeDevStudioScope(const startup::WorkspaceWindowSession& session,
                            const startup::Scope& scope);

// One open workspace window, listed most recently active first.
struct VibeDevStudioWindowRank {
  // The window's workspace session is in the panel's verified scope. A
  // window outside it is never chosen, whatever it holds or how it is shown.
  bool in_scope = false;
  // 0 none, 1 an address, 2 a pinned address, 3 a verified project tab.
  int project = 0;
  // Visible and not minimized.
  bool on_screen = false;
};

// The Mac panel floats over every app, so its Open in studio has no tab of
// its own. Only windows in the panel's scope are candidates. Among them a
// window that already holds the project wins, best match first; then the
// front on-screen one; then the most recent hidden or minimized one.
// std::nullopt when no window is in scope.
std::optional<size_t> PickVibeDevStudioWindow(
    base::span<const VibeDevStudioWindowRank> windows);

// UI sequence. The normal workspace window of `profile` whose workspace
// session is in `scope` and that should own the panel's Open in studio for
// `project_id`, minimized windows included. nullptr when no window of that
// scope is open; the caller fails rather than borrow another workspace.
// OpenVibeDevProjectTab shows and activates it.
BrowserWindowInterface* FindVibeDevStudioWindow(Profile& profile,
                                                const startup::Scope& scope,
                                                std::string_view project_id);

// Blocking. The caller supplies verified native custody and a canonical
// project ID. Approval is scoped to this session and the ID in the response.
bool CanOpenVibeDevProject(const startup::WorkspaceWindowSession& session,
                           std::string_view project_id,
                           std::string_view task_id);

namespace internal {
// Parses the registered preview URL only when the engine's listener proof
// agrees with the advertised endpoint.
GURL ParseVerifiedVibeDevPreviewUrl(std::string_view response,
                                    int engine_port,
                                    base::Uuid* verified_generation = nullptr);
}  // namespace internal

struct VerifiedVibeDevPreview {
  GURL url;
  base::Uuid generation;
  uint32_t engine_pid;
  bool operator==(const VerifiedVibeDevPreview&) const = default;
};

// Blocking. Returns a ready, verified localhost endpoint only while the
// original workspace session and the installed native engine are current.
std::optional<VerifiedVibeDevPreview> ReadVibeDevLocalPreview(
    const startup::WorkspaceWindowSession& session,
    std::string_view project_id);

struct CommittedVibeDevPreviewProof {
  std::string project;
  base::Uuid listener_generation;
  uint32_t engine_pid;
  base::TimeTicks checked_at;
  bool MatchesListener(const CommittedVibeDevPreviewProof& other) const {
    return project == other.project &&
           listener_generation == other.listener_generation &&
           engine_pid == other.engine_pid;
  }
};

// Blocking. Requires an installed native engine serving the workspace's
// loopback endpoint. The observed preview holder set must predate the fetch
// of the browser's direct localhost document.
std::optional<CommittedVibeDevPreviewProof> LookupCommittedVibeDevPreview(
    const startup::WorkspaceRoster& roster,
    const startup::WorkspaceWindowSession* session,
    const GURL& origin,
    base::Time navigation_start);

// UI sequence. Call only after membership verification, with the original
// workspace session still attached to the invoking window.
bool OpenVibeDevProjectTab(BrowserWindowInterface& source,
                           const startup::WorkspaceWindowSession& session,
                           std::string_view project_id,
                           std::string_view task_id,
                           bool show_preview = false,
                           std::string_view diff_request_id = {},
                           std::string_view terminal_thread = {},
                           std::string_view terminal_session = {});

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_UI_VIBEDEV_PROJECT_TABS_H_
