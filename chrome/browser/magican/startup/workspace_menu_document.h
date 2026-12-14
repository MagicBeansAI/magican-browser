// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_WORKSPACE_MENU_DOCUMENT_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_WORKSPACE_MENU_DOCUMENT_H_

#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/values.h"

namespace content {
class NavigationThrottleRegistry;
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace magican::startup {

inline constexpr char kWorkspaceMenuUrl[] =
    "chrome-untrusted://magican-app/workspace-menu";

using WorkspaceMenuReply = base::OnceCallback<void(base::DictValue)>;
using WorkspaceMenuInvoke =
    base::RepeatingCallback<void(content::RenderFrameHost&,
                                 std::string_view,
                                 base::DictValue,
                                 WorkspaceMenuReply)>;

// Only the native toolbar bubble registers this surface.
void RegisterWorkspaceMenu(content::WebContents& contents,
                           WorkspaceMenuInvoke invoke,
                           base::RepeatingClosure clear_sheet);
const WorkspaceMenuInvoke* GetWorkspaceMenu(content::RenderFrameHost& frame);
inline constexpr char kTapeKeepSheetUrl[] =
    "chrome-untrusted://magican-app/tape-keep-sheet";
void RegisterTapeKeepSheet(content::WebContents& contents,
                           std::string channel,
                           base::OnceClosure dismiss);
const std::string* GetTapeKeepSheetChannel(content::RenderFrameHost& frame);

void MaybeAddWorkspaceMenuThrottle(
    content::NavigationThrottleRegistry& registry);

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_WORKSPACE_MENU_DOCUMENT_H_
