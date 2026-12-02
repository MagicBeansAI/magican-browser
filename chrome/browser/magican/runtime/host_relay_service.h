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
//
// One browser process per user relays: the one holding the flock on
// <support>/run/host-relay.lock, taken on the relay thread before the first
// session and released at stop (self r1 m3). A second browser instance of
// the same user, with another --user-data-dir, finds the lock held and
// never relays. Neither does a test browser: browser_tests run with
// --test-type, and chrome_browser_main.cc does not start the relay then.
// ChromeDriver also adds --test-type (=webdriver,
// chrome/test/chromedriver/chrome_launcher.cc:112), so a browser started by
// ChromeDriver or Selenium never relays either, even when it owns the
// runtime lifecycle and no other browser runs.
//
// The relay thread's first task also runs the browser-start sweep of
// leftover API-key env-files, SweepStaleContainerEnvFilesAtStartup
// (container_create.h), whatever the marker says (P2-02 slice 4b self r1
// I1). A test browser skips it; its mutations still sweep under the lease.
void MaybeStartHostRelay();

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_HOST_RELAY_SERVICE_H_
