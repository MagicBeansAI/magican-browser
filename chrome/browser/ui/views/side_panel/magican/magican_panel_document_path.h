// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_MAGICAN_PANEL_DOCUMENT_PATH_H_
#define CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_MAGICAN_PANEL_DOCUMENT_PATH_H_

#include <string_view>

namespace magican {

inline constexpr std::string_view kMagicanSidePanelPath = "/side-panel";

// The native Thread document host is retired; the panel always loads the
// tool document, and the Composer floor owns chat.
inline constexpr std::string_view MagicanPanelDocumentPath() {
  return kMagicanSidePanelPath;
}

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_MAGICAN_PANEL_DOCUMENT_PATH_H_
