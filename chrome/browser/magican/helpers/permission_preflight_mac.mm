// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/permission_preflight_mac.h"

#import <AVFoundation/AVFoundation.h>
#import <ApplicationServices/ApplicationServices.h>
#include <CoreGraphics/CoreGraphics.h>

#include "base/notreached.h"

namespace magican::helpers {

MicrophoneGrant ReadMicrophoneGrant() {
  switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio]) {
    case AVAuthorizationStatusAuthorized:
      return MicrophoneGrant::kGranted;
    case AVAuthorizationStatusNotDetermined:
      return MicrophoneGrant::kUnknown;
    case AVAuthorizationStatusRestricted:
    case AVAuthorizationStatusDenied:
      return MicrophoneGrant::kMissing;
  }
  return MicrophoneGrant::kUnknown;
}

bool HasScreenRecordingGrant() {
  return CGPreflightScreenCaptureAccess();
}

const char* MicrophoneGrantWord(MicrophoneGrant grant) {
  switch (grant) {
    case MicrophoneGrant::kGranted:
      return "granted";
    case MicrophoneGrant::kUnknown:
      return "unknown";
    case MicrophoneGrant::kMissing:
      return "missing";
  }
  NOTREACHED();
}

base::DictValue ReadNativePermissionStatus() {
  return base::DictValue()
      .Set("microphone", MicrophoneGrantWord(ReadMicrophoneGrant()))
      .Set("accessibility", AXIsProcessTrusted() ? "granted" : "missing")
      .Set("screen_recording",
           HasScreenRecordingGrant() ? "granted" : "missing");
}

}  // namespace magican::helpers
