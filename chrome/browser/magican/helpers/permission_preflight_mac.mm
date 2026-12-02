// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/permission_preflight_mac.h"

#import <AVFoundation/AVFoundation.h>
#import <ApplicationServices/ApplicationServices.h>
#include <CoreGraphics/CoreGraphics.h>

#include "base/no_destructor.h"
#include "base/notreached.h"

namespace magican::helpers {
namespace {

using os::OsAvailability;
using os::PermissionGrant;
using os::PermissionKind;

PermissionGrant ReadMicrophoneGrant() {
  switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio]) {
    case AVAuthorizationStatusAuthorized:
      return PermissionGrant::kGranted;
    case AVAuthorizationStatusNotDetermined:
      return PermissionGrant::kUnknown;
    case AVAuthorizationStatusRestricted:
    case AVAuthorizationStatusDenied:
      return PermissionGrant::kMissing;
  }
  return PermissionGrant::kUnknown;
}

class HelperPermissionStatus final : public os::PermissionStatus {
 public:
  OsAvailability Availability() const override {
    return OsAvailability::kSupported;
  }

  os::OsResult<PermissionGrant> Read(PermissionKind kind) const override {
    switch (kind) {
      case PermissionKind::kMicrophone:
        return ReadMicrophoneGrant();
      case PermissionKind::kAccessibility:
        return AXIsProcessTrusted() ? PermissionGrant::kGranted
                                    : PermissionGrant::kMissing;
      case PermissionKind::kScreenRecording:
        return CGPreflightScreenCaptureAccess() ? PermissionGrant::kGranted
                                                : PermissionGrant::kMissing;
      default:
        return PermissionStatus::Read(kind);
    }
  }
};

}  // namespace

const os::PermissionStatus& HelperPermissions() {
  static const base::NoDestructor<HelperPermissionStatus> permissions;
  return *permissions;
}

bool HasMicrophoneGrant() {
  return HelperPermissions()
             .Read(PermissionKind::kMicrophone)
             .value_or(PermissionGrant::kUnknown) == PermissionGrant::kGranted;
}

bool HasScreenRecordingGrant() {
  return HelperPermissions()
             .Read(PermissionKind::kScreenRecording)
             .value_or(PermissionGrant::kUnknown) == PermissionGrant::kGranted;
}

const char* PermissionWord(PermissionGrant grant) {
  switch (grant) {
    case PermissionGrant::kGranted:
      return "granted";
    case PermissionGrant::kUnknown:
      return "unknown";
    case PermissionGrant::kMissing:
      return "missing";
  }
  NOTREACHED();
}

base::DictValue ReadNativePermissionStatus() {
  const auto& permissions = HelperPermissions();
  return base::DictValue()
      .Set("microphone",
           PermissionWord(permissions.Read(PermissionKind::kMicrophone)
                              .value_or(PermissionGrant::kUnknown)))
      .Set("accessibility",
           PermissionWord(permissions.Read(PermissionKind::kAccessibility)
                              .value_or(PermissionGrant::kUnknown)))
      .Set("screen_recording",
           PermissionWord(permissions.Read(PermissionKind::kScreenRecording)
                              .value_or(PermissionGrant::kUnknown)));
}

}  // namespace magican::helpers
