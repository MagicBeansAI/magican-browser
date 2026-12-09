// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_MENU_REACHABILITY_H_
#define CHROME_BROWSER_MAGICAN_MENUS_MENU_REACHABILITY_H_

// Whether a Magican context-menu action may call the engine. The pure
// function is the test seam. The current-engine check reads the token file
// and the session store and must run off the UI thread.
namespace magican::menus {

// Both have to hold. A token with no stored session, or a session with no
// token, leaves the action grey.
bool ActionsEnabled(bool host_token_parses, bool session_stored);

// Blocking. Parses the host-gateway token and the engine session, then
// wipes both. False when either is missing, and on platforms with no
// session store. Never call this on the UI thread.
bool CurrentEngineActionsEnabled();

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_MENU_REACHABILITY_H_
