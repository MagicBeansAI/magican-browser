// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_WORKSPACE_SWITCHER_H_
#define CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_WORKSPACE_SWITCHER_H_

#include <optional>
#include <string>

#include "base/functional/callback_forward.h"
#include "chrome/browser/magican/startup/workspace_session.h"

class BrowserWindowInterface;

namespace ui {
class Accelerator;
}  // namespace ui

namespace magican {

bool WorkspaceSwitcherEnabled(BrowserWindowInterface& browser);
// Handles File > New Window for a workspace-tagged normal browser. A
// browsing-only window retains the workspace hint when issuance is unavailable.
bool OpenNewWorkspaceWindow(BrowserWindowInterface& source);
// Recover a hinted normal window only from an exact verified restore identity.
// The callback runs after the new native session is attached.
void RestoreWorkspaceWindow(BrowserWindowInterface& browser,
                            base::OnceClosure on_restored);
void ReadWorkspaceMenu(
    BrowserWindowInterface& browser,
    base::OnceCallback<void(std::optional<startup::WorkspaceRoster>)> callback);
void ActivateWorkspace(BrowserWindowInterface& source,
                       startup::WorkspaceRoster roster,
                       std::string workspace_id);
// Records the detach the person confirmed in `source`'s menu against the
// window's own binding, before the engine call. It is kept until a window on
// the new set is confirmed or the engine refuses it, and dropped with the
// window.
void AuthorizeWorkspaceDetach(BrowserWindowInterface& source,
                              std::string request_id);
// The confirmed detach for `source`, while `source` is still bound to the
// same row.
std::optional<startup::AuthorizedWorkspaceDetach> AuthorizedDetachForWindow(
    BrowserWindowInterface& source);
// Records an engine result that produced no window: kNoReceipt keeps the
// request for an exact retry, kRefused forgets it.
void SettleWorkspaceDetach(BrowserWindowInterface& source,
                           startup::WorkspaceDetachOutcome outcome);
// Detach-only roster read for `source`'s confirmed request. It uses the
// window's own custody and requires the same owner, principal, engine, route
// and generation as the binding, but accepts the row on a new set, which
// ReadWorkspaceMenu refuses once the engine committed. Without a confirmed
// request it returns nothing.
void ReadWorkspaceRosterForDetach(
    BrowserWindowInterface& source,
    base::OnceCallback<void(std::optional<startup::WorkspaceRoster>)> callback);
// After the engine detached `source`'s workspace onto a fresh sign-in set,
// re-reads the roster, checks it shows exactly the receipt's workspace,
// generation and new set, and opens the workspace on that set. `done` runs
// with true once a window on the new set is open and before the stale window
// closes; with false the stale window stays open, refuses to act, and keeps the
// confirmed request so an exact retry can fetch the receipt again.
void ReopenWorkspaceAfterDetach(BrowserWindowInterface& source,
                                startup::DetachedSignInSet receipt,
                                base::OnceCallback<void(bool)> done);
bool HandleWorkspaceAccelerator(BrowserWindowInterface& browser,
                                const ui::Accelerator& accelerator);

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_WORKSPACE_SWITCHER_H_
