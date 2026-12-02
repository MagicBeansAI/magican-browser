// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LOCAL_DATA_H_
#define CHROME_BROWSER_MAGICAN_OS_LOCAL_DATA_H_

#include <string>
#include <string_view>

#include "base/time/time.h"
#include "chrome/browser/magican/os/permission_status.h"

namespace magican::os {

class LocalData {
 public:
  virtual ~LocalData() = default;
  virtual OsAvailability Availability() const;
  // Read Full Disk Access without touching the database.
  virtual OsResult<PermissionGrant> MessagesAccess() const;
  // Admitted gateway worker only. The adapter owns the fixed path and its
  // read-only SQL policy. Rows stay serialized for the current route.
  virtual OsResult<std::string> QueryMessages(std::string_view sql,
                                              base::TimeDelta timeout,
                                              int wake_fd) const;
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LOCAL_DATA_H_
