// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_THREAD_ASK_HANDLER_H_
#define CHROME_BROWSER_MAGICAN_MENUS_THREAD_ASK_HANDLER_H_

#include <string>

#include "base/functional/callback.h"
#include "ui/base/unowned_user_data/scoped_unowned_user_data.h"

class BrowserWindowInterface;

namespace content {
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace magican::menus {

// Connects one source window's menu actions to its panel without a Views
// dependency. Returning true claims the action, including a later refusal.
class ThreadAskHandler {
 public:
  using Handler = base::RepeatingCallback<bool(
      content::WebContents&,
      content::RenderFrameHost*,
      bool,
      const std::string&,
      bool)>;

  ThreadAskHandler(BrowserWindowInterface& browser, Handler handler);
  ~ThreadAskHandler();

  static bool TryOpen(content::WebContents* contents,
                      content::RenderFrameHost* selection_frame,
                      bool require_selection,
                      const std::string& draft_prompt = {},
                      bool report_refusal = false);

  DECLARE_USER_DATA(ThreadAskHandler);

 private:
  const Handler handler_;
  ui::ScopedUnownedUserData<ThreadAskHandler> registration_;
};

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_THREAD_ASK_HANDLER_H_
