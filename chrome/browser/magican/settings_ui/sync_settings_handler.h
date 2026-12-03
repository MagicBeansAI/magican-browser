// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_UI_SYNC_SETTINGS_HANDLER_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_UI_SYNC_SETTINGS_HANDLER_H_

#include <string_view>

#include "base/values.h"
#include "chrome/browser/magican/settings_ui/settings_ui_service.h"

namespace content {
class RenderFrameHost;
}

namespace magican::settings_ui {

// Commands that start with "sync", from the admitted Magican settings frame.
// Not added to the security-sensitive command map in settings_ui_service: the
// frame was already admitted, and these stay on this handler.
void HandleSyncSettingsCommand(content::RenderFrameHost& frame,
                               std::string_view command,
                               base::DictValue args,
                               SettingsReply reply);

}  // namespace magican::settings_ui

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_UI_SYNC_SETTINGS_HANDLER_H_
