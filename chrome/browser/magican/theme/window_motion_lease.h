// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_THEME_WINDOW_MOTION_LEASE_H_
#define CHROME_BROWSER_MAGICAN_THEME_WINDOW_MOTION_LEASE_H_

#include <stdint.h>

#include <optional>

#include "base/functional/callback_helpers.h"

class BrowserWindowInterface;

namespace content {
class RenderFrameHost;
}

namespace magican::motion {

struct WindowMotionSnapshot {
  int window_id;
  int native_moments;
};

// UI sequence. A native one-shot gets a reservation until completion. An
// empty result asks the caller to settle without animation.
base::ScopedClosureRunner AcquireWindowMoment(BrowserWindowInterface& window);

// The caller admits the actual packaged document and resolves its window.
// The renderer can report only the moment count for that document.
WindowMotionSnapshot ReportWindowMotion(BrowserWindowInterface& window,
                                        content::RenderFrameHost& frame,
                                        std::optional<int> moments);

enum class WindowMotionKind { kFlourish, kAmbient, kMoment };

// Shared UI-sequence admission. The caller owns |request_id| within the
// admitted document, and repeats are idempotent while the reservation is live.
bool ReserveWindowMotion(BrowserWindowInterface& window,
                         content::RenderFrameHost& frame,
                         WindowMotionKind kind,
                         uint64_t request_id);
void ReleaseWindowMotion(BrowserWindowInterface& window,
                         content::RenderFrameHost& frame,
                         uint64_t request_id);

}  // namespace magican::motion

#endif  // CHROME_BROWSER_MAGICAN_THEME_WINDOW_MOTION_LEASE_H_
