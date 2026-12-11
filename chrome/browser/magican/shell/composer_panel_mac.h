// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_COMPOSER_PANEL_MAC_H_
#define CHROME_BROWSER_MAGICAN_SHELL_COMPOSER_PANEL_MAC_H_

namespace views {
class Widget;
}

namespace magican::shell {

void SetComposerPanelIgnoresMouse(views::Widget& widget, bool ignore);
bool ComposerPanelPrefersReducedMotion();
bool ComposerPanelPrimaryButtonDown();

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_COMPOSER_PANEL_MAC_H_
