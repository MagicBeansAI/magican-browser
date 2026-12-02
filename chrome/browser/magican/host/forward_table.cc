// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/forward_table.h"

#include <algorithm>
#include <array>
#include <utility>

namespace magican::host {

bool IsCheckedHostRoute(std::string_view method, std::string_view path) {
  // Group 1 handlers exist beside this table. Add a pair only after C1's
  // end-of-dev test for that path passes. Until then every path, including
  // the group 1 GETs, is still forwarded to Tauri.
  constexpr std::array<std::pair<std::string_view, std::string_view>, 0>
      kCheckedRoutes{};
  return std::ranges::find(kCheckedRoutes, std::pair(method, path)) !=
         kCheckedRoutes.end();
}

}  // namespace magican::host
