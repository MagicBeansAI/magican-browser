// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_FRAME_INSTALLED_APP_ORIGIN_H_
#define CHROME_BROWSER_UI_VIEWS_FRAME_INSTALLED_APP_ORIGIN_H_

#include <string>

#include "content/public/browser/weak_document_ptr.h"

class BrowserWindowInterface;

namespace magican {

void OpenIsolatedInstalledApp(BrowserWindowInterface& owner,
                              content::WeakDocumentPtr source,
                              std::string installation_id,
                              std::string app_route);

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_FRAME_INSTALLED_APP_ORIGIN_H_
