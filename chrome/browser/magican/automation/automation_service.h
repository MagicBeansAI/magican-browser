// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SERVICE_H_

#include "base/files/scoped_file.h"
#include "chrome/browser/magican/automation/client_identity.h"

namespace magican::automation {

class BrowserAutomationHost;

// --magican-automation-socket=<path>: serve the restricted automation client
// on the unix socket at <path> instead of <data_root>/run/browser.sock
// (contract v1 §1.1, plans/work/out/contract-browser-sock-v1.md). Only with
// --magican-native-automation; without that switch nothing listens.
inline constexpr char kAutomationSocketSwitch[] = "magican-automation-socket";

// --magican-automation-allow-unverified-peers: developer escape from the peer
// code-signing check (lane authority B). Any process of the browser's user
// may then connect and claim any client. Honoured only in non-official builds
// (it is not even read when OFFICIAL_BUILD is defined), only with a
// non-default --user-data-dir, and never on by default. Without it, an
// unsigned or ad-hoc signed browser does not open the socket at all.
inline constexpr char kAllowUnverifiedPeersSwitch[] =
    "magican-automation-allow-unverified-peers";

// Starts the automation server when --magican-native-automation is present.
// Call once on the UI thread after the browser has started. It stops when the
// app terminates.
void MaybeStartFromCommandLine();

// Whether this browser runs headless (--headless; P5-headless b, the server
// form). It has no window: the lane overlay, the Wheel and the menus stay
// off, and anything that would show a lane in a window is refused with
// kHeadlessNoWindowRefusal.
bool IsHeadlessBrowser();

// The fixed refusal for showing a lane in a window on a headless browser,
// such as promoting a tab-less lane to a tab (P5-headless a and b; C1,
// 3 Dec 17:55).
inline constexpr char kHeadlessNoWindowRefusal[] =
    "no window on a headless browser";

// The running host, for in-process consumers of its lane observers (contract
// v1 §9): null when automation is off. UI thread. It lives until the app
// terminates; re-fetch it rather than keep it, and skip removing an observer
// when it is null by then.
BrowserAutomationHost* GetBrowserAutomationHost();

// Gap 5: one end of a new private endpoint with `role`
// (AutomationServer::OpenPrivateEndpoint), for the Edge worker in this
// process. Invalid when automation is off or the endpoint could not be made.
// UI thread.
base::ScopedFD OpenPrivateEndpoint(InternalRole role);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SERVICE_H_
