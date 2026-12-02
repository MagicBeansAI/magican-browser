// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/microphone_request_mac.h"

#import <AVFoundation/AVFoundation.h>

#include <utility>

#include "base/memory/ref_counted.h"
#include "base/no_destructor.h"

namespace magican::helpers {
namespace {

class HelperPermissionRequest final : public os::PermissionRequest {
 public:
  os::OsAvailability Availability() const override {
    return os::OsAvailability::kSupported;
  }

  void Request(os::PermissionKind kind, Reply reply) override {
    if (kind != os::PermissionKind::kMicrophone) {
      PermissionRequest::Request(kind, std::move(reply));
      return;
    }
    const auto completion =
        base::MakeRefCounted<base::RefCountedData<Reply>>(std::move(reply));
    [AVCaptureDevice
        requestAccessForMediaType:AVMediaTypeAudio
                completionHandler:^(BOOL granted) {
                  std::move(completion->data)
                      .Run(granted ? os::PermissionGrant::kGranted
                                   : os::PermissionGrant::kMissing);
                }];
  }
};

}  // namespace

os::PermissionRequest& HelperPermissionRequests() {
  static base::NoDestructor<HelperPermissionRequest> requests;
  return *requests;
}

}  // namespace magican::helpers
