// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_MENU_ACTIONS_H_
#define CHROME_BROWSER_MAGICAN_MENUS_MENU_ACTIONS_H_

#include <optional>
#include <string_view>

#include "chrome/browser/magican/menus/assist_payloads.h"
#include "content/public/browser/global_routing_id.h"

// What each item does once clicked. Each runs after the menu has closed and
// owns everything it needs, so the menu's lifetime does not matter. UI
// thread.
namespace magican::menus {

// "Magican": reads the clicked frame (contextual_assist_menu.js:195-208),
// then opens Assist (:120-161). An explicit secure answer opens state
// "secure" with no field text, title, or page and frame location. Any
// other failure, while the frame is still the same document, posts
// admission-failed with no field text. A gone frame sends nothing. Ask
// does not open Thread. Where the packaged floor owns chat the Ask routes
// to the Composer floor through the Thread Ask capture instead; the
// panel path below runs only on explicit legacy hosts.
void RunAskFromMenu(MenuClick click,
                    content::GlobalRenderFrameHostId frame,
                    bool open_menu = false);

// "Ask Magican about this page" (contextual_assist_menu.js:163-193).
// Same floor routing as RunAskFromMenu.
void RunAskAboutPage(MenuClick click, bool open_menu = false);

// A writing item. `action_id` is the catalog id. On the packaged floor the
// item routes to the one Composer bar through the captured Ask, carrying
// WritingActionDraftPrompt(action_id) into the draft; selection actions
// require a live selection. On an explicit legacy host the payload carries
// actionId and display "menu". A page action does not read the field and
// does not open Thread. A selection action uses the same secure-field
// script as Ask.
void RunMenuWritingAction(MenuClick click,
                          content::GlobalRenderFrameHostId frame,
                          std::string action_id,
                          bool page);

// The reviewed Composer draft prompt for a catalog writing action, or ""
// when the id is not a known writing action.
const char* WritingActionDraftPrompt(std::string_view action_id);

// "Save selection to Magican Notes". The same secure-field admission as Ask
// runs first. A bound window uses its verified Workspace Notes route. The
// legacy saveSelectionToNotes event is used for unbound windows.
void RunSaveSelectionToNotes(MenuClick click);

// True only when the page script affirmatively says the field is not
// secure, the document and navigation are still the ones that were
// clicked, and the frame URL still matches. A missing script answer is
// not an admission.
bool SelectionProbeAdmits(bool may_read,
                          bool same_document,
                          bool same_navigation,
                          bool url_still_matches,
                          std::optional<bool> secure);

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_MENU_ACTIONS_H_
