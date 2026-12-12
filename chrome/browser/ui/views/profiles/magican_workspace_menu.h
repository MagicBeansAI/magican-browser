// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_WORKSPACE_MENU_H_
#define CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_WORKSPACE_MENU_H_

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
                               content::WebContents& contents);

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_WORKSPACE_MENU_H_
