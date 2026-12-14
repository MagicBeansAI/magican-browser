// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/permission_request_mac.h"

#import <AVFoundation/AVFoundation.h>
#import <ApplicationServices/ApplicationServices.h>
#include <CoreGraphics/CoreGraphics.h>

#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/memory/ref_counted.h"
#include "base/task/bind_post_task.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/threading/scoped_blocking_call.h"

namespace magican::os {

namespace {

using Grant = PermissionGrant;

// Runs on a blocking worker: the prompt call returns as soon as the macOS
// prompt is up and reads back the grant in force at that moment.
Grant RequestAccessibility() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  NSDictionary* options = @{(__bridge id)kAXTrustedCheckOptionPrompt : @YES};
  return AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)options)
             ? Grant::kGranted
             : Grant::kMissing;
}

Grant RequestScreenCapture() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  return CGRequestScreenCaptureAccess() ? Grant::kGranted : Grant::kMissing;
}

Grant RequestListenEvents() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  return CGRequestListenEventAccess() ? Grant::kGranted : Grant::kMissing;
}

void RunBlocking(base::OnceCallback<Grant()> work,
                 PermissionRequest::Reply reply) {
  auto callbacks = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::TaskPriority::USER_BLOCKING,
           base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
          std::move(work), std::move(callbacks.first))) {
    std::move(callbacks.second).Run(Grant::kUnknown);
  }
}

class MacPermissionRequestImpl final : public PermissionRequest {
 public:
  OsAvailability Availability() const override {
    return OsAvailability::kSupported;
  }

  void Request(PermissionKind kind, Reply reply) override {
    if (!MacPermissionRequestHandles(kind)) {
      // Full Disk Access, Speech Recognition and Messages Automation keep
      // their caller routes.
      PermissionRequest::Request(kind, std::move(reply));
      return;
    }
    if (kind == PermissionKind::kMicrophone) {
      // The TCC completion handler runs on an arbitrary queue; the reply
      // belongs on the caller's sequence. The helper's microphone adapter
      // posts the same way (helpers/microphone_request_mac.mm).
      const auto posted = base::MakeRefCounted<base::RefCountedData<Reply>>(
          base::BindPostTaskToCurrentDefault(std::move(reply)));
      [AVCaptureDevice
          requestAccessForMediaType:AVMediaTypeAudio
                  completionHandler:^(BOOL granted) {
                    std::move(posted->data)
                        .Run(granted ? Grant::kGranted : Grant::kMissing);
                  }];
      return;
    }
    switch (kind) {
      case PermissionKind::kAccessibility:
        RunBlocking(base::BindOnce(&RequestAccessibility), std::move(reply));
        return;
      case PermissionKind::kScreenRecording:
        RunBlocking(base::BindOnce(&RequestScreenCapture), std::move(reply));
        return;
      case PermissionKind::kInputMonitoring:
        RunBlocking(base::BindOnce(&RequestListenEvents), std::move(reply));
        return;
      default:
        // Unreachable: MacPermissionRequestHandles is exhaustive.
        break;
    }
    PermissionRequest::Request(kind, std::move(reply));
  }
};

}  // namespace

bool MacPermissionRequestHandles(PermissionKind kind) {
  switch (kind) {
    case PermissionKind::kMicrophone:
    case PermissionKind::kAccessibility:
    case PermissionKind::kScreenRecording:
    case PermissionKind::kInputMonitoring:
      return true;
    case PermissionKind::kFullDiskAccess:
    case PermissionKind::kSpeechRecognition:
    case PermissionKind::kMessagesAutomation:
      return false;
  }
  return false;
}

std::unique_ptr<PermissionRequest> CreateMacPermissionRequest() {
  return std::make_unique<MacPermissionRequestImpl>();
}

}  // namespace magican::os
