// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_MAGICAN_PANEL_DOCUMENT_PATH_H_
#define CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_MAGICAN_PANEL_DOCUMENT_PATH_H_

#include <string_view>

#include "chrome/common/magican_ui_origin.h"

namespace magican {

inline constexpr std::string_view kMagicanSidePanelPath = "/side-panel";
inline constexpr std::string_view kMagicanThreadPath =
    chrome::kMagicanLegacyThreadDocumentPath;

// Only a panel that needs the legacy binding uses the private document.
inline constexpr std::string_view MagicanPanelDocumentPath(
    bool thread_binding_enabled) {
  return thread_binding_enabled ? kMagicanThreadPath : kMagicanSidePanelPath;
}

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_MAGICAN_PANEL_DOCUMENT_PATH_H_
