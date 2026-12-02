// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LOGIN_ITEM_H_
#define CHROME_BROWSER_MAGICAN_OS_LOGIN_ITEM_H_

#include "chrome/browser/magican/os/os_capability.h"

namespace magican::os {

class LoginItem {
 public:
  virtual ~LoginItem() = default;
  virtual OsAvailability Availability() const;
  // A status read. Existing runtime installers own LaunchAgent mutations.
  virtual OsResult<bool> Enabled() const;
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LOGIN_ITEM_H_
