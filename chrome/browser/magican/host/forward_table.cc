// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/forward_table.h"

#include <algorithm>
#include <array>
#include <utility>

namespace magican::host {

bool IsCheckedHostRoute(std::string_view method, std::string_view path) {
  // Check in exact method/path pairs with a production browser handler.
  // Unchecked routes have no provider. Legacy AX still needs shared I/O
  // arbitration with typed actions and Edge before it can be checked in.
  if (path.starts_with("/host/ax/")) {
    return false;
  }
  using Route = std::pair<std::string_view, std::string_view>;
  constexpr auto kCheckedRoutes = std::to_array<Route>({
      {"GET", "/health"},
      {"GET", "/host/automation/status"},
      {"GET", "/host/imessage/status"},
      {"GET", "/host/permissions/status"},
      {"GET", "/host/presence/restart"},
      {"GET", "/host/presence/start"},
      {"GET", "/host/presence/status"},
      {"GET", "/host/presence/stop"},
      {"GET", "/host/runtime/endpoints"},
      {"GET", "/host/speech/status"},
      {"GET", "/host/status"},
      {"POST", "/host/app/open"},
      {"POST", "/host/app/pending-approvals"},
      {"POST", "/host/applescript"},
      {"POST", "/host/imessage/query"},
      {"POST", "/host/reminders/create"},
      {"POST", "/host/screen/capture"},
      {"POST", "/host/speech/synthesize"},
      {"POST", "/host/speech/transcribe"},
      {"POST", "/host/ui/android-observation"},
  });
  // The readiness response and the database query must use one TCC identity.
  static_assert((std::ranges::find(kCheckedRoutes,
                                   Route{"GET", "/host/imessage/status"}) !=
                 kCheckedRoutes.end()) ==
                (std::ranges::find(kCheckedRoutes,
                                   Route{"POST", "/host/imessage/query"}) !=
                 kCheckedRoutes.end()));
  return std::ranges::find(kCheckedRoutes, std::pair(method, path)) !=
         kCheckedRoutes.end();
}

}  // namespace magican::host
