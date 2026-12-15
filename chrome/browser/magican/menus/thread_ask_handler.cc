// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/thread_ask_handler.h"

#include <utility>

#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "components/tabs/public/tab_interface.h"

namespace magican::menus {

DEFINE_USER_DATA(ThreadAskHandler);

ThreadAskHandler::ThreadAskHandler(BrowserWindowInterface& browser,
                                   Handler handler)
    : handler_(std::move(handler)),
      registration_(browser.GetUnownedUserDataHost(), *this) {}

ThreadAskHandler::~ThreadAskHandler() = default;

bool ThreadAskHandler::TryOpen(content::WebContents* contents,
                               content::RenderFrameHost* selection_frame,
                               bool require_selection,
                               const std::string& draft_prompt,
                               bool report_refusal) {
  auto* tab =
      contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  auto* browser = tab ? tab->GetBrowserWindowInterface() : nullptr;
  auto* owner = browser ? Get(browser->GetUnownedUserDataHost()) : nullptr;
  return owner && owner->handler_.Run(*contents, selection_frame,
                                      require_selection, draft_prompt,
                                      report_refusal);
}

}  // namespace magican::menus
