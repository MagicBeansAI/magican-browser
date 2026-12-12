// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_LOCATION_BAR_DOORS_REQUEST_H_
#define CHROME_BROWSER_UI_VIEWS_LOCATION_BAR_DOORS_REQUEST_H_

#include <string>
#include <string_view>

#include "base/strings/escape.h"
#include "chrome/common/magican_ui_origin.h"
#include "url/gurl.h"

namespace magican {

// Fragment protocol for chrome-untrusted://magican-app/doors. The page assigns
// a hash so the browser sees a same-document navigation. An empty fragment is
// the document opening. It is not a Loom handoff and not a route.
enum class DoorsRequestKind {
  kOpen,
  kFocusLoom,
  kOpenRoute,
  kClose,
  kIgnore,
};

struct DoorsRequest {
  DoorsRequestKind kind = DoorsRequestKind::kIgnore;
  // Path and query, only when kind is kOpenRoute. One of the sheet rows.
  std::string route;
};

// The sheet rows. Exact match, including the Wishes query. A longer
// settings path, an extra query, or a scheme is not a row.
inline bool IsDoorsRoute(std::string_view route) {
  return route == "/work" || route == "/chat" || route == "/crew" ||
         route == "/work?view=goals" || route == "/notes" || route == "/apps" ||
         route == "/vibe" || route == "/settings";
}

inline GURL DoorsDocumentUrl() {
  return GURL(std::string(chrome::kPackagedMagicanUiOrigin) + "/doors");
}

inline GURL DoorsRouteUrl(std::string_view route) {
  if (!IsDoorsRoute(route)) {
    return GURL();
  }
  return GURL(std::string(chrome::kPackagedMagicanUiOrigin) +
              std::string(route));
}

inline DoorsRequest ParseDoorsFragment(std::string_view fragment) {
  DoorsRequest request;
  if (fragment.empty()) {
    request.kind = DoorsRequestKind::kOpen;
    return request;
  }
  if (fragment == "focus-loom") {
    request.kind = DoorsRequestKind::kFocusLoom;
    return request;
  }
  if (fragment == "close") {
    request.kind = DoorsRequestKind::kClose;
    return request;
  }
  constexpr std::string_view kOpenPrefix = "open=";
  if (fragment.starts_with(kOpenPrefix)) {
    std::string route = base::UnescapeURLComponent(
        fragment.substr(kOpenPrefix.size()),
        base::UnescapeRule::SPACES | base::UnescapeRule::PATH_SEPARATORS |
            base::UnescapeRule::URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS);
    if (IsDoorsRoute(route)) {
      request.kind = DoorsRequestKind::kOpenRoute;
      request.route = std::move(route);
      return request;
    }
  }
  request.kind = DoorsRequestKind::kIgnore;
  return request;
}

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_LOCATION_BAR_DOORS_REQUEST_H_
