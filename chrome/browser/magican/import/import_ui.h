// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_UI_H_
#define CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_UI_H_

#include "content/public/browser/web_ui_controller.h"
#include "content/public/browser/webui_config.h"

namespace magican::browser_import {

// chrome://magican-import (magican://import): the unified-ui import page
// (design section 5, appendix A.1), in a regular, non-incognito profile
// only. Without the built page assets it shows an "unavailable" page and
// registers no message handler.
class ImportUI : public content::WebUIController {
 public:
  explicit ImportUI(content::WebUI* web_ui);
  ImportUI(const ImportUI&) = delete;
  ImportUI& operator=(const ImportUI&) = delete;
  ~ImportUI() override;
};

class ImportUIConfig : public content::DefaultWebUIConfig<ImportUI> {
 public:
  ImportUIConfig();
  bool IsWebUIEnabled(content::BrowserContext* context) override;
};

}  // namespace magican::browser_import

#endif  // CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_UI_H_
