// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_MENU_ACTIONS_H_
#define CHROME_BROWSER_MAGICAN_MENUS_MENU_ACTIONS_H_

#include "chrome/browser/magican/menus/assist_payloads.h"
#include "content/public/browser/global_routing_id.h"

// What each item does once clicked. Each runs after the menu has closed and
// owns everything it needs, so the menu's lifetime does not matter. UI
// thread.
namespace magican::menus {

// "Magican": reads the clicked frame (contextual_assist_menu.js:195-208),
// refuses a secure field, then opens the desktop's assist (:120-161). Unlike
// the extension, it also sends nothing when the frame's answer is missing,
// so an unverified selection never leaves the browser.
void RunAskFromMenu(MenuClick click, content::GlobalRenderFrameHostId frame);

// "Ask Magican about this page" (contextual_assist_menu.js:163-193).
void RunAskAboutPage(MenuClick click);

// A writing item. `action_id` is the catalog id. The payload carries
// actionId and display "menu". A page action does not read the field and
// does not open Thread. A selection action uses the same secure-field
// script as Ask.
void RunMenuWritingAction(MenuClick click,
                          content::GlobalRenderFrameHostId frame,
                          std::string action_id,
                          bool page);

// "Save selection to Magican Notes" (notes_capture_menu.js:71-104): sends
// Magican.saveSelectionToNotes to Magician, which files the note. No
// credential sits in the browser.
void RunSaveSelectionToNotes(MenuClick click);

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_MENU_ACTIONS_H_
