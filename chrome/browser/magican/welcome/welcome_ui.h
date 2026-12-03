// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_UI_H_
#define CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_UI_H_

#include "content/public/browser/default_web_ui_config.h"
#include "content/public/browser/web_ui_controller.h"

namespace magican::welcome {

bool HasWelcomeAssets();

class WelcomeUI : public content::WebUIController {
 public:
  explicit WelcomeUI(content::WebUI* web_ui);
  ~WelcomeUI() override;
};

class WelcomeUIConfig : public content::DefaultWebUIConfig<WelcomeUI> {
 public:
  WelcomeUIConfig();
  ~WelcomeUIConfig() override;

  bool IsWebUIEnabled(content::BrowserContext* context) override;
};

}  // namespace magican::welcome

#endif  // CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_UI_H_
