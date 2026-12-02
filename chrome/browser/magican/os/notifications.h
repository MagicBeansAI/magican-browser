// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_NOTIFICATIONS_H_
#define CHROME_BROWSER_MAGICAN_OS_NOTIFICATIONS_H_

#include "chrome/browser/magican/os/os_capability.h"

namespace magican::os {

class Notifications {
 public:
  virtual ~Notifications() = default;
  virtual OsAvailability Availability() const;
  // A concrete instance represents the caller's already-admitted surface.
  // For the helper this runs on the AppKit main sequence.
  virtual OsResult<void> SetVisible(bool visible);
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_NOTIFICATIONS_H_
