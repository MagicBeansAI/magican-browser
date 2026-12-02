// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SERVICE_H_

#include "base/files/scoped_file.h"
#include "chrome/browser/magican/automation/client_identity.h"
#include "chrome/browser/magican/automation/default_socket_policy.h"

namespace magican::automation {

class BrowserAutomationHost;

// kAutomationSocketSwitch (--magican-automation-socket) and the rules for the
// implicit <data_root>/run/browser.sock live in default_socket_policy.h.
// Nothing listens while chrome::features::kMagicanNativeAutomation is off.

// --magican-automation-allow-unverified-peers: developer escape from the peer
// code-signing check (lane authority B). Any process of the browser's user
// may then connect and claim any client. Honoured only in non-official builds
// (it is not even read when OFFICIAL_BUILD is defined), only with a
// non-default --user-data-dir, and never on by default. Without it, an
// unsigned or ad-hoc signed browser does not open the socket at all.
inline constexpr char kAllowUnverifiedPeersSwitch[] =
    "magican-automation-allow-unverified-peers";

// Starts the automation server unless kMagicanNativeAutomation is off or
// ShouldBindAutomationSocket() refuses this launch (default_socket_policy.h).
// When another browser already serves the path, retries every 10 seconds
// until it can bind, so the main browser takes the socket once a stray
// instance exits. Call once on the UI thread after the browser has started.
// It stops, and stops retrying, when the app terminates.
void MaybeStartFromCommandLine();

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
