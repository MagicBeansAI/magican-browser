// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/microphone_request_mac.h"

#import <AVFoundation/AVFoundation.h>

namespace magican::helpers {

void RequestMicrophoneAccess(MicrophoneRequestReply reply) {
  [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio
                           completionHandler:^(BOOL granted) {
                             reply(granted);
                           }];
}

}  // namespace magican::helpers
