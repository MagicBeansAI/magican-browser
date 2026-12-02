// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/permission_request.h"

#include <utility>

namespace magican::os {

OsAvailability PermissionRequest::Availability() const {
  return OsAvailability::kUnsupported;
}

void PermissionRequest::Request(PermissionKind, Reply reply) {
  std::move(reply).Run(base::unexpected(OsFailure{OsError::kUnsupported, {}}));
}

}  // namespace magican::os
