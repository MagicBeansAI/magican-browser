// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_WORKSPACE_SWITCHER_H_
#define CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_WORKSPACE_SWITCHER_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback_forward.h"
#include "base/unguessable_token.h"
#include "chrome/browser/magican/startup/workspace_session.h"

class BrowserWindowInterface;
class Profile;

namespace ui {
class Accelerator;
}  // namespace ui

namespace magican {

bool WorkspaceSwitcherEnabled(BrowserWindowInterface& browser);
// Chrome profile offers must not take over the avatar of a fenced or
// signed-in Magican window.
bool WorkspaceOwnsAvatarPromo(BrowserWindowInterface& browser);
// Handles File > New Window for a workspace-tagged normal browser. A
// browsing-only window retains the workspace hint when issuance is unavailable.
bool OpenNewWorkspaceWindow(BrowserWindowInterface& source);
// Open a verified workspace from a surface that has no browser window of its
// own. The callback receives nullptr on failure and can decline the new window.
void OpenDetachedWorkspaceWindow(
    Profile& profile,
    scoped_refptr<startup::WorkspaceWindowSession> session,
    base::OnceCallback<bool(BrowserWindowInterface*)> prepare);
// Recover a hinted normal window only from an exact verified restore identity.
// The callback runs after the new native session is attached.
void RestoreWorkspaceWindow(BrowserWindowInterface& browser,
                            base::OnceClosure on_restored);
void ReadWorkspaceMenu(
    BrowserWindowInterface& browser,
    base::OnceCallback<void(std::optional<startup::WorkspaceRoster>)> callback);
// Orders an explicit Workspace selection before it starts the roster read.
base::UnguessableToken BeginWorkspaceSwitchRequest();
bool IsCurrentWorkspaceSwitchRequest(const base::UnguessableToken& request);
void ActivateWorkspace(BrowserWindowInterface& source,
                       startup::WorkspaceRoster roster,
                       std::string workspace_id);
// Explicit avatar action. The source stays open until its hosted app
// documents have committed under the exact destination generation.
void ReassignWorkspaceWindow(BrowserWindowInterface& source,
                             startup::WorkspaceRoster roster,
                             std::string_view workspace_id,
                             std::string_view generation,
                             base::OnceCallback<void(bool)> done);
void MigrateWorkspaceSignIns(BrowserWindowInterface& source,
                             startup::WorkspaceRoster roster,
                             startup::WorkspaceSignInMigration migration,
                             base::OnceCallback<void(bool)> on_migrated);

// Starts the engine round trip for the detach the person confirmed in
// `source`'s menu, before the engine call, and returns the request to send.
// The first confirmation is recorded against the window's own binding and kept
// until a window on the new set is confirmed or the engine refuses that exact
// request id, and dropped with the window. While it is unresolved a later
// confirmation never replaces it: it gets nullopt while the recorded request
// is running and otherwise the recorded request itself, to replay.
std::optional<startup::AuthorizedWorkspaceDetach> AuthorizeWorkspaceDetach(
    BrowserWindowInterface& source,
    std::string request_id);
// The confirmed detach for `source`, while `source` is still bound to the
// same row.
std::optional<startup::AuthorizedWorkspaceDetach> AuthorizedDetachForWindow(
    BrowserWindowInterface& source);
// Records an engine result that produced no window for exactly `request_id`:
// kNoReceipt keeps the request for an exact retry, kRefused forgets it. An
// outcome for any other id changes nothing.
void SettleWorkspaceDetach(BrowserWindowInterface& source,
                           std::string_view request_id,
                           startup::WorkspaceDetachOutcome outcome);
// Detach-only roster read for `source`'s confirmed request. It uses the
// window's own custody and requires the same owner, principal, engine, route
// and generation as the binding, but accepts the row on a new set, which
// ReadWorkspaceMenu refuses once the engine committed. Without a confirmed
// request it returns nothing.
void ReadWorkspaceRosterForDetach(
    BrowserWindowInterface& source,
    base::OnceCallback<void(std::optional<startup::WorkspaceRoster>)> callback);
// After the engine detached `source`'s workspace onto a fresh sign-in set for
// `request_id`, re-reads the roster, checks it shows exactly the receipt's
// workspace, generation and new set, and opens the workspace on that set.
// Every path settles `request_id` (and only it) before `done` runs. `done`
// runs with true once a window on the new set is open and before the stale
// window closes; with false the stale window stays open, refuses to act, and
// keeps the confirmed request so an exact retry can fetch the receipt again.
void ReopenWorkspaceAfterDetach(BrowserWindowInterface& source,
                                std::string request_id,
                                startup::DetachedSignInSet receipt,
                                base::OnceCallback<void(bool)> done);
bool HandleWorkspaceAccelerator(BrowserWindowInterface& browser,
                                const ui::Accelerator& accelerator);

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_WORKSPACE_SWITCHER_H_
