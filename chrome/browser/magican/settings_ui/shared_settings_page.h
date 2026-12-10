// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_UI_SHARED_SETTINGS_PAGE_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_UI_SHARED_SETTINGS_PAGE_H_

#include "chrome/common/magican_ui_origin.h"
#include "url/gurl.h"

namespace magican::settings_ui {

// Same hosts as the settings command's loopback check. A selected engine on
// one of these hosts is the local engine, which no longer serves the UI.
inline bool HasLoopbackHost(const GURL& url) {
  return url.host() == "127.0.0.1" || url.host() == "localhost" ||
         url.host() == "[::1]";
}

// Page opened by Magican Settings on chrome://magican-settings.
// The loopback engine (:3002) answers 404 for every UI path. Production
// therefore uses chrome::GetMagicanUiOrigin(): the packaged
// chrome-untrusted://magican-app origin, or a localhost preview when that
// switch is set. A non-loopback selected engine still serves its own UI.
// The section is applied later as the URL ref and is not part of this page.
inline GURL SharedSettingsPageUrl(const GURL& selected_engine) {
  const GURL origin = HasLoopbackHost(selected_engine)
                          ? chrome::GetMagicanUiOrigin()
                          : selected_engine;
  return origin.Resolve("/settings?embed=1&host=browser&device=Mac");
}

}  // namespace magican::settings_ui

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_UI_SHARED_SETTINGS_PAGE_H_
