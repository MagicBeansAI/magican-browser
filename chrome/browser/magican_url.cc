// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican_url.h"

#include <string_view>

#include "base/strings/escape.h"
#include "chrome/common/url_constants.h"
#include "net/base/url_util.h"
#include "url/gurl.h"

namespace chrome {

bool IsMagicanDesktopLink(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIs(kMagicanScheme)) {
    return false;
  }

  const std::string_view host = url.host();
  const std::string_view path = url.path();
  if ((host == "android-observation" &&
       (path.empty() || path == "/play-integrity")) ||
      (host.empty() && (path == "/android-observation" ||
                        path == "/android-observation/play-integrity"))) {
    return true;
  }

  const bool connect_route =
      (host == "connect" && (path.empty() || path == "/")) ||
      (host.empty() && (path == "/connect" || path == "/connect/" ||
                        path == "connect" || path == "connect/"));
  if (!connect_route) {
    return false;
  }
  for (net::QueryIterator query(url); !query.IsAtEnd(); query.Advance()) {
    if (base::UnescapeURLComponent(query.GetKey(),
                                   base::UnescapeRule::NORMAL) == "kind" &&
        query.GetUnescapedValue() == "desktop") {
      return true;
    }
  }
  return false;
}

}  // namespace chrome
