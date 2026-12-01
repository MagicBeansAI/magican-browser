// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_HOST_RELAY_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_HOST_RELAY_SERVICE_H_

namespace magican::runtime {

// Tauri starts its container host relay monitor with the app
// (main.rs:1010). This starts the browser's on its own thread, once. It
// does nothing unless the runtime-lifecycle owner marker names the browser
// (D2, D3), and it relays only while the placement is a managed local
// container with host_gateway.enabled. It stops at app termination, without
// blocking the UI thread. UI thread.
void MaybeStartHostRelay();

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_HOST_RELAY_SERVICE_H_
