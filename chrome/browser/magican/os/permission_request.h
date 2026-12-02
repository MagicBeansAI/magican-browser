// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_PERMISSION_REQUEST_H_
#define CHROME_BROWSER_MAGICAN_OS_PERMISSION_REQUEST_H_

#include "base/functional/callback.h"
#include "chrome/browser/magican/os/permission_status.h"

namespace magican::os {

class PermissionRequest {
 public:
  virtual ~PermissionRequest() = default;
  virtual OsAvailability Availability() const;

  using Reply = base::OnceCallback<void(OsResult<PermissionGrant>)>;

  // The existing UI or signed helper caller must spend its authorization
  // before calling. The concrete adapter documents its callback sequence.
  virtual void Request(PermissionKind kind, Reply reply);
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_PERMISSION_REQUEST_H_
