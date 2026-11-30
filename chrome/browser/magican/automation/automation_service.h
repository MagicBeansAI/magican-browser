// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SERVICE_H_

namespace magican::automation {

// --magican-automation-socket=<path>: serve the restricted automation client
// on the unix socket at <path> (plans/work/contract-browser-sock.md). Without
// it nothing listens.
inline constexpr char kAutomationSocketSwitch[] = "magican-automation-socket";

// Starts the automation server when the switch is present. Call once on the
// UI thread after the browser has started. It stops when the app terminates.
void MaybeStartFromCommandLine();

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SERVICE_H_
