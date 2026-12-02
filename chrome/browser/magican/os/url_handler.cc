// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/url_handler.h"

namespace magican::os {

OsAvailability UrlHandler::Availability() const {
  return OsAvailability::kUnsupported;
}

OsResult<void> UrlHandler::Open(const GURL&) {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

}  // namespace magican::os
