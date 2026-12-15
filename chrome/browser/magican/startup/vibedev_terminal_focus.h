// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_VIBEDEV_TERMINAL_FOCUS_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_VIBEDEV_TERMINAL_FOCUS_H_

#include "build/build_config.h"

#if BUILDFLAG(IS_LINUX)
#include <string_view>

#include "base/unguessable_token.h"
#endif

class BrowserWindowInterface;

namespace content {
class RenderFrameHost;
class WebContents;
}
namespace ui {
class Accelerator;
}

namespace magican::startup {

#if BUILDFLAG(IS_LINUX)
// Binds an admitted pinned Studio tab to the exact live Workspace child key.
void BindLinuxWorkspaceStudioTerminal(content::WebContents& contents,
                                      const base::UnguessableToken& key,
                                      std::string_view project);
#endif

bool IsVibeDevTerminalDocument(content::RenderFrameHost& frame);
bool ReportVibeDevTerminalFocus(content::RenderFrameHost& frame, bool focused);
bool ShouldYieldVibeDevTerminalShortcut(BrowserWindowInterface& window,
                                        const ui::Accelerator& accelerator);

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_VIBEDEV_TERMINAL_FOCUS_H_
