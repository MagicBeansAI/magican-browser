// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_VIBEDEV_TERMINAL_FOCUS_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_VIBEDEV_TERMINAL_FOCUS_H_

class BrowserWindowInterface;

namespace content {
class RenderFrameHost;
}
namespace ui {
class Accelerator;
}

namespace magican::startup {

bool IsVibeDevTerminalDocument(content::RenderFrameHost& frame);
bool ReportVibeDevTerminalFocus(content::RenderFrameHost& frame, bool focused);
bool ShouldYieldVibeDevTerminalShortcut(BrowserWindowInterface& window,
                                        const ui::Accelerator& accelerator);

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_VIBEDEV_TERMINAL_FOCUS_H_
