// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_PERMISSION_STATUS_H_
#define CHROME_BROWSER_MAGICAN_OS_PERMISSION_STATUS_H_

#include "chrome/browser/magican/os/os_capability.h"

namespace magican::os {

enum class PermissionKind {
  kMicrophone,
  kAccessibility,
  kScreenRecording,
  kFullDiskAccess,
  kInputMonitoring,
  kSpeechRecognition,
  kMessagesAutomation,
};

enum class PermissionGrant { kGranted, kMissing, kUnknown };
class PermissionStatus {
 public:
  virtual ~PermissionStatus() = default;
  virtual OsAvailability Availability() const;
  // Read the caller process's status without prompting or opening a service.
  virtual OsResult<PermissionGrant> Read(PermissionKind kind) const;
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_PERMISSION_STATUS_H_
