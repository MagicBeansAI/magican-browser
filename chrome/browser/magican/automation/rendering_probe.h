// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_RENDERING_PROBE_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_RENDERING_PROBE_H_

#include "base/functional/callback_forward.h"
#include "base/time/time.h"

namespace content {
class WebContents;
}  // namespace content

namespace magican::automation {

// How long a visible page has to draw an animation frame
// (automation_surface.js:27-32).
inline constexpr base::TimeDelta kRenderingProbeFrameWait =
    base::Milliseconds(1500);

enum class RenderingProbeResult {
  // The page reported visible and drew a frame.
  kRenders,
  // The page answered that it is hidden.
  kHidden,
  // The page was visible but the same document drew no frame in time.
  kNoFrame,
  // No answer that says anything about background rendering: the page is
  // loading, the frame went away or navigated between the two steps, or it
  // did not answer in time. The next check tries again.
  kInconclusive,
};

// Whether a task tab in the owner's window keeps rendering in the background
// (contract v1 §4.1, design-C2-p1-core.md §2.1), from the primary main frame
// of `contents`.
//
// The extension's probe was one promise (automation_surface.js:27-32,
// :196-210). Scripts run with ExecuteJavaScriptInIsolatedWorld are not
// awaited (local_frame_mojo_handler.cc:1017, kDoNotWait), so the same test
// runs in two calls in ISOLATED_WORLD_ID_CHROME_INTERNAL: the first checks
// visibility and asks for a frame, the second reads whether it came. A
// random nonce ties the two to one document. The page never sees either
// script, and no CDP session is involved.
//
// `done` is called once, asynchronously, on the UI thread.
void ProbeRendering(content::WebContents* contents,
                    base::OnceCallback<void(RenderingProbeResult)> done);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_RENDERING_PROBE_H_
