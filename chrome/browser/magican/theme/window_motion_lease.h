// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_THEME_WINDOW_MOTION_LEASE_H_
#define CHROME_BROWSER_MAGICAN_THEME_WINDOW_MOTION_LEASE_H_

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

}  // namespace magican::motion

#endif  // CHROME_BROWSER_MAGICAN_THEME_WINDOW_MOTION_LEASE_H_
