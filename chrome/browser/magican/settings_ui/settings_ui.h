// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_UI_SETTINGS_UI_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_UI_SETTINGS_UI_H_

#include "content/public/browser/web_ui_controller.h"
#include "content/public/browser/webui_config.h"

namespace magican::settings_ui {

class SettingsUI : public content::WebUIController {
 public:
  explicit SettingsUI(content::WebUI* web_ui);
  ~SettingsUI() override;
};

class SettingsUIConfig : public content::DefaultWebUIConfig<SettingsUI> {
 public:
  SettingsUIConfig();
  bool IsWebUIEnabled(content::BrowserContext* browser_context) override;
};

}  // namespace magican::settings_ui

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_UI_SETTINGS_UI_H_
