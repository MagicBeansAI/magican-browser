// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/forward_table.h"

#include <algorithm>
#include <array>
#include <utility>

namespace magican::host {

bool IsCheckedHostRoute(std::string_view method, std::string_view path) {
  // Legacy AX shares physical desktop I/O with typed actions and Edge in
  // Tauri. Keep AX there until the owners use the same arbitration mechanism.
  if (path.starts_with("/host/ax/")) {
    return false;
  }
  // Add a method/path pair together with its native handler after its
  // end-of-dev checkpoint passes. Until then Tauri owns all handlers.
  constexpr std::array<std::pair<std::string_view, std::string_view>, 0>
      kCheckedRoutes{};
  return std::ranges::find(kCheckedRoutes, std::pair(method, path)) !=
         kCheckedRoutes.end();
}

}  // namespace magican::host
