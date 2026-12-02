// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_TRAY_H_
#define CHROME_BROWSER_MAGICAN_OS_TRAY_H_

#include "chrome/browser/magican/os/os_capability.h"

namespace magican::os {

class Tray {
 public:
  virtual ~Tray() = default;
  virtual OsAvailability Availability() const;
  // Chromium's current status tray keeps its own cross-platform owner.
  // The default interface exposes only availability.
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_TRAY_H_
