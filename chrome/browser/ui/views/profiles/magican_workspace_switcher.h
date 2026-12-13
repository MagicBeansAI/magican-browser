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
class Profile;

namespace ui {
class Accelerator;
}  // namespace ui

namespace magican {

bool WorkspaceSwitcherEnabled(BrowserWindowInterface& browser);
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
void ActivateWorkspace(BrowserWindowInterface& source,
                       startup::WorkspaceRoster roster,
                       std::string workspace_id);
bool HandleWorkspaceAccelerator(BrowserWindowInterface& browser,
                                const ui::Accelerator& accelerator);

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_WORKSPACE_SWITCHER_H_
