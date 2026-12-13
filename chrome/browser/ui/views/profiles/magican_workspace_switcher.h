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
// After the engine detached `source`'s workspace onto a fresh sign-in set,
// re-reads the roster, checks it shows exactly the receipt's workspace,
// generation and new set, opens the workspace on that set and then closes the
// stale window. A window that cannot be reopened is left open and refuses to
// act, because its session still names the previous set.
void ReopenWorkspaceAfterDetach(BrowserWindowInterface& source,
                                startup::DetachedSignInSet receipt);
bool HandleWorkspaceAccelerator(BrowserWindowInterface& browser,
                                const ui::Accelerator& accelerator);

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_WORKSPACE_SWITCHER_H_
