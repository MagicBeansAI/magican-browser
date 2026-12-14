// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_COCOA_DOCK_ATTENTION_H_
#define CHROME_BROWSER_UI_COCOA_DOCK_ATTENTION_H_

namespace chrome {

// Browser-process Dock attention for "a run needs you" (BM26 Path A). The
// shell observes the waiting-state transition and is the trusted trigger:
// it requests the informational Dock bounce itself, then starts the Dock
// tile's attention cycle for the same moment. All on the UI thread.

// When Magican is not frontmost, requests a single informational Dock
// bounce (NSInformationalRequest) and starts the Dock tile's 1.2 s
// attention cycle. No-op when the app is frontmost, hidden, or a request
// is already outstanding, so a once-per-waiting-transition caller may call
// this on every transition. Under reduced motion the system bounce is
// still requested (it is outside the app's control); only the tile
// animation does not start.
void MagicanRequestDockAttention();

// Cancels an outstanding attention request that activation never
// fulfilled, e.g. when the waiting state clears first. No-op when no
// request is outstanding.
void MagicanCancelDockAttention();

}  // namespace chrome

#endif  // CHROME_BROWSER_UI_COCOA_DOCK_ATTENTION_H_
