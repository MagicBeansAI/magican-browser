// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/forward_table.h"

#include <algorithm>
#include <array>
#include <utility>

#include "build/build_config.h"

namespace magican::host {

bool IsCheckedHostRoute(std::string_view method, std::string_view path) {
  // On macOS, Edge and local AX enter the same fenced Group 4 dispatcher.
  if (path.starts_with("/host/ax/")) {
    return BUILDFLAG(IS_MAC) && method == "POST";
  }
  // Check in exact method/path pairs with a production browser handler.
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
      // The Desktop Helper's routes (helpers::IsDesktopHelperRoute). Without
      // them here the gateway answered 404 before reaching ServeHelperRoute.
      {"POST", "/host/contextual-assist/open"},
      {"POST", "/host/imessage/query"},
      {"POST", "/host/overlay/draw"},
      {"POST", "/host/overlay/status"},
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
