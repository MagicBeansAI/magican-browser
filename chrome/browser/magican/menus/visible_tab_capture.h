// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_VISIBLE_TAB_CAPTURE_H_
#define CHROME_BROWSER_MAGICAN_MENUS_VISIBLE_TAB_CAPTURE_H_

#include <string>

#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/synchronization/atomic_flag.h"
#include "base/types/expected.h"

namespace content {
class WebContents;
}  // namespace content

namespace magican::menus {

// The PNG as base64, or why there is none.
using VisibleTabCaptureCallback =
    base::OnceCallback<void(base::expected<std::string, std::string>)>;

// Set on the UI sequence on loss of the pinned document or OS focus. The
// compositor and PNG worker can read it without using browser objects.
using VisibleTabCaptureCancellation = base::RefCountedData<base::AtomicFlag>;

// What chrome.tabs.captureVisibleTab(windowId, {format: 'png'}) did for the
// extension (contextual_assist_background.js:166-168), done natively as
// tabs_api.cc and web_contents_capture_client.cc:32-97 do it: refused when
// screenshots are disabled by policy, then CopyFromSurface of the whole
// visible surface at device scale, PNG without alpha. Plain
// CopyFromSurface, not CopyFromSurfaceSecure: the image leaves the browser
// (to Magician and on to a model), so it must stay subject to capture
// prevention. Encodes off the UI thread; answers on the calling sequence.
void CaptureVisibleTabPng(
    content::WebContents* contents,
    base::RepeatingCallback<bool()> still_valid,
    scoped_refptr<VisibleTabCaptureCancellation> cancellation,
    VisibleTabCaptureCallback callback);

// The front tab's visible surface for the composer's "+ Context" capture chip
// (AU1.shell.SC27): the same refusals as CaptureVisibleTabPng (no-AI tab,
// screenshots disabled by policy, no view), then downscaled so the long edge
// is at most kVisibleTabJpegMaxEdge and encoded as JPEG no larger than
// kVisibleTabJpegMaxBytes. Only this tab's surface; never an OS screen
// capture, so no screen-recording permission is involved.
inline constexpr int kVisibleTabJpegMaxEdge = 1600;
inline constexpr size_t kVisibleTabJpegMaxBytes = 1'000'000;

struct VisibleTabJpeg {
  std::string base64;
  int width = 0;
  int height = 0;
};
using VisibleTabJpegCallback =
    base::OnceCallback<void(base::expected<VisibleTabJpeg, std::string>)>;

void CaptureVisibleTabJpeg(
    content::WebContents* contents,
    base::RepeatingCallback<bool()> still_valid,
    scoped_refptr<VisibleTabCaptureCancellation> cancellation,
    VisibleTabJpegCallback callback);

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_VISIBLE_TAB_CAPTURE_H_
