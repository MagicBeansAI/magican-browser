// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_MENU_REACHABILITY_H_
#define CHROME_BROWSER_MAGICAN_MENUS_MENU_REACHABILITY_H_

#include <optional>
#include <string>

// Whether a Magican context-menu action may call the selected engine.
// A stored token is not reachability. The pure functions are the test seam.
// The current-engine check speaks to that route, off the UI thread, and
// wipes any session it reads.
namespace magican::menus {

// What a bounded check of the selected engine route found.
enum class RouteReadiness {
  // No route, or the route did not answer as an authenticated session.
  kStopped,
  // The route answered and refused the session (missing, expired, revoked).
  kExpired,
  // The route accepted the session.
  kReady,
};

// Only a ready route enables engine actions. The Everyday Magic check does
// not use this.
bool ActionsEnabled(RouteReadiness readiness);

// `reached` is false when the request was not completed. 200 is ready.
// 401 and 403 are an expired or rejected session. Any other answer is
// treated as stopped.
RouteReadiness ClassifyRouteReply(bool reached, int http_status);

// Blocking. Asks the selected engine whether this browser's session is
// accepted. No keychain prompt. False off macOS and Linux, and when the
// call must not run. Never call this on the UI thread.
bool CurrentEngineActionsEnabled();

// Blocking. The engine session for the selected route, or nullopt when
// there is none. No keychain prompt. The caller wipes the returned token.
// Never call this on the UI thread.
std::optional<std::string> ReadPresentedEngineSession();

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_MENU_REACHABILITY_H_
