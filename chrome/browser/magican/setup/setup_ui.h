// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETUP_SETUP_UI_H_
#define CHROME_BROWSER_MAGICAN_SETUP_SETUP_UI_H_

#include <string>

#include "base/memory/weak_ptr.h"
#include "base/values.h"
#include "content/public/browser/web_ui_controller.h"
#include "content/public/browser/webui_config.h"

class Profile;

namespace magican::setup {

class SetupUI : public content::WebUIController {
 public:
  explicit SetupUI(content::WebUI* web_ui);
  ~SetupUI() override;

 private:
  enum class Action { kStatus, kOpenSettings, kProbe, kRelaunch, kSkip };

  void Handle(Action action, const base::ListValue& args);
  void ReadStatus();
  void FinishProbe(std::string row, std::string status);
  void Reply(base::DictValue status);
  void Relaunch();

  bool busy_ = false;
  std::string message_;
  std::string messages_status_ = "unknown";
  base::WeakPtrFactory<SetupUI> weak_factory_{this};
};

class SetupUIConfig : public content::DefaultWebUIConfig<SetupUI> {
 public:
  SetupUIConfig();
  bool IsWebUIEnabled(content::BrowserContext* context) override;
};

void ShowSetupWindow(Profile* profile);

}  // namespace magican::setup

#endif  // CHROME_BROWSER_MAGICAN_SETUP_SETUP_UI_H_
