// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_UI_SETTINGS_UI_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_UI_SETTINGS_UI_SERVICE_H_

#include <string_view>

#include "base/functional/callback_forward.h"
#include "base/values.h"

class GURL;

namespace content {
class RenderFrameHost;
}

namespace magican::settings_ui {

inline constexpr char kSettingsHost[] = "magican-settings";
inline constexpr char kSettingsUrl[] = "chrome://magican-settings/";
inline constexpr char kSettingsInvokeMessage[] = "magicanInvoke";

// Shared with the Phase 0 Magican display alias on integration.
GURL GetMagicanUiOrigin();
bool IsServerSettingsUrl(const GURL& url);
bool IsLocalSettingsUrl(const GURL& url);
bool IsActiveRegularPrimaryFrame(content::RenderFrameHost& frame);

using SettingsReply = base::OnceCallback<void(base::DictValue)>;

// The caller supplies the admitted frame. The command dispatcher owns the
// closed operation list, selected origin and transient activation check.
void RunSettingsUiCommand(content::RenderFrameHost& frame,
                          std::string_view command,
                          base::DictValue args,
                          SettingsReply reply);

base::DictValue SettingsUiError(std::string_view error);

}  // namespace magican::settings_ui

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_UI_SETTINGS_UI_SERVICE_H_
