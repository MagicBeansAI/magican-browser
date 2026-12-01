// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_USER_INPUT_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_USER_INPUT_H_

#include <optional>

#include "base/time/time.h"

namespace magican::automation {

// The last user-interaction input event an owned tab received
// (WebContentsObserver::DidGetUserInteraction: a mouse-down, touch-start,
// key-down or scroll start, web_contents_impl.cc:343-352).
struct TabInteraction {
  // DevTools marks every input event it injects with
  // blink::WebInputEvent::kFromDebugger (input_handler.cc:92-104): a lane's
  // Input.dispatch* click, never the user's own.
  bool from_debugger = false;
  base::TimeTicks at;
};

// SD7 (C1, 1 Dec 21:40): whether a page an owned tab opened belongs to the
// user rather than the lane. It does when the user's own input (one not
// injected through DevTools) reached the tab within `window` before `now`,
// the span a user gesture keeps a page activated
// (blink::kActivationLifespan). A middle- or Cmd-click on a link, or a
// window.open the user's click triggered, then stays the user's; a page the
// lane's injected click opens, or one script opens with no recent input,
// joins the lane.
bool OpenedByUser(const std::optional<TabInteraction>& last,
                  base::TimeTicks now,
                  base::TimeDelta window);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_USER_INPUT_H_
