// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EDGE_EDGE_SETTINGS_UI_H_
#define CHROME_BROWSER_MAGICAN_EDGE_EDGE_SETTINGS_UI_H_

#include "content/public/browser/web_ui_controller.h"
#include "content/public/browser/webui_config.h"

namespace magican::edge {

class EdgeSettingsUI : public content::WebUIController {
 public:
  explicit EdgeSettingsUI(content::WebUI* web_ui);
  ~EdgeSettingsUI() override;

 private:
  enum class Action {
    kRetry,
    kEnroll,
    kConfirm,
    kCancel,
    kRevoke,
    kIroh,
    kHttps
  };

  void SendStatus(const base::ListValue&);
  void HandleAction(Action action, const base::ListValue&);
};

class EdgeSettingsUIConfig final
    : public content::DefaultWebUIConfig<EdgeSettingsUI> {
 public:
  EdgeSettingsUIConfig();
  bool IsWebUIEnabled(content::BrowserContext* context) override;
};

}  // namespace magican::edge

#endif  // CHROME_BROWSER_MAGICAN_EDGE_EDGE_SETTINGS_UI_H_
