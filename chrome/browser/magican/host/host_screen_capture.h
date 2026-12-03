// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_HOST_SCREEN_CAPTURE_H_
#define CHROME_BROWSER_MAGICAN_HOST_HOST_SCREEN_CAPTURE_H_

#include <string_view>

#include "chrome/browser/magican/host/native_route_reply.h"

namespace magican::os {
class Capture;
}

namespace magican::host {

// POST /host/screen/capture through `capture`, after framing and admission.
// The request is {"display"?: int >= 0, "region"?: "x,y,w,h",
// "window"?: bool}. The reply is {"image_b64", "content_type":"image/png",
// "width", "height"}.
//
// macOS: ScreenCommand gives a command, which runs on this worker and
// writes a PNG, as before. A platform whose ScreenCommand answers
// kUnsupported (Linux, P7-linux L10) captures in process through
// Capture::CaptureScreen; this worker waits for the reply and stops early
// when `wake_fd` closes. The worker needs base::WithBaseSyncPrimitives().
RouteReply ScreenCaptureRoute(const os::Capture& capture,
                              std::string_view body,
                              int wake_fd);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_HOST_SCREEN_CAPTURE_H_
