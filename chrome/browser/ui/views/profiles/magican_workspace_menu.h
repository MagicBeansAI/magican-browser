// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_WORKSPACE_MENU_H_
#define CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_WORKSPACE_MENU_H_

#include "base/functional/callback_forward.h"

class BrowserWindowInterface;
namespace content {
class WebContents;
}
namespace views {
class Widget;
}

namespace magican {

void BindPackagedWorkspaceMenu(BrowserWindowInterface& browser,
                               views::Widget& widget,
                               content::WebContents& contents,
                               base::RepeatingCallback<void(bool)> set_sheet);

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_WORKSPACE_MENU_H_
