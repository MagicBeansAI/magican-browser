// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_USER_INPUT_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_USER_INPUT_H_

#include <optional>

#include "base/time/time.h"

namespace magican::automation {

enum class InputSource { kUser, kDebugger, kNativeMagican };

// The user's own activating input on an owned tab, from
// WebContentsObserver::DidGetUserInteraction (web_contents_impl.cc:343-352).
struct TabInteraction {
  // When the user's own latest activating input reached the tab. An input
  // DevTools injected never moves or clears it, so a lane's click inside the
  // user's gesture cannot take the user's page.
  std::optional<base::TimeTicks> last_user_input;
};

// Records and returns whether this is the user's own activating input. The
// browser observer supplies the event provenance. Scroll starts don't grant
// activation and can be built without the source modifier.
bool RecordInteraction(TabInteraction& record,
                       bool activating,
                       InputSource source,
                       base::TimeTicks now);

// SD7 (C1, 1 Dec 21:40): whether a page an owned tab opened belongs to the
// user rather than the lane. It does when the user's own activating input
// reached the tab within `window` before `now`, the span a user gesture
// keeps a page activated (blink::kActivationLifespan), whatever the lane
// injected since. A middle- or Cmd-click on a link, or a window.open the
// user's click triggered, stays the user's; a page the lane's injected
// click opens, or one script opens, with no recent input of the user's,
// joins the lane. A lane popup within the window of the user's input goes
// to the user: the safe side.
bool OpenedByUser(const TabInteraction& record,
                  base::TimeTicks now,
                  base::TimeDelta window);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_USER_INPUT_H_
