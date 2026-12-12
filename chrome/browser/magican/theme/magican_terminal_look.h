// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_THEME_MAGICAN_TERMINAL_LOOK_H_
#define CHROME_BROWSER_MAGICAN_THEME_MAGICAN_TERMINAL_LOOK_H_

class BrowserWindowInterface;

namespace gfx {
class FontList;
}

namespace magican::theme {

bool UsesTerminalLook(const BrowserWindowInterface* browser);
gfx::FontList TerminalFontList(const gfx::FontList& standard_font);

}  // namespace magican::theme

#endif  // CHROME_BROWSER_MAGICAN_THEME_MAGICAN_TERMINAL_LOOK_H_
