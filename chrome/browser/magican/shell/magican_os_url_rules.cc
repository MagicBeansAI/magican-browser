// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_os_url_rules.h"

#include <optional>
#include <string>

#include "chrome/browser/magican/shell/magican_app_path.h"
#include "chrome/browser/magican_url.h"
#include "chrome/common/url_constants.h"

namespace magican::shell {

OsUrlRoute ClassifyOsUrl(const GURL& url) {
  if (!url.SchemeIs(chrome::kMagicanScheme)) {
    return OsUrlRoute::kNotMagican;
  }
  if (!url.is_valid()) {
    return OsUrlRoute::kInvalid;
  }
  if (chrome::IsMagicanDesktopLink(url)) {
    return OsUrlRoute::kDesktopLink;
  }
  const std::optional<std::string> path = AppPathFromDeepLink(url);
  if (!path) {
    return OsUrlRoute::kInvalid;
  }
  // AppPathFromDeepLink() appends any query or fragment, so an exact match
  // here also means there is none.
  if (*path == "/quick-automate" || *path == "/quick-automate/") {
    return OsUrlRoute::kQuickAutomate;
  }
  const std::optional<AppDestination> destination = ResolveAppPath(*path);
  if (destination &&
      destination->kind == AppDestination::Kind::kAttentionWindow) {
    return OsUrlRoute::kAttention;
  }
  return OsUrlRoute::kUiTab;
}

bool ShellCanServeLaunchProfile(const void* shell_profile,
                                const void* launch_profile) {
  return !shell_profile || !launch_profile || shell_profile == launch_profile;
}

}  // namespace magican::shell
