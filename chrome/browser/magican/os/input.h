// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_INPUT_H_
#define CHROME_BROWSER_MAGICAN_OS_INPUT_H_

#include "chrome/browser/magican/os/permission_status.h"

namespace magican::os {

class Input {
 public:
  virtual ~Input() = default;
  virtual OsAvailability Availability() const;
  // Query the current grant without creating a tap.
  virtual OsResult<PermissionGrant> ReadMonitoring() const;
  // A listen-only probe. It must leave no installed tap or run loop source.
  virtual OsResult<PermissionGrant> ProbeMonitoring() const;
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_INPUT_H_
