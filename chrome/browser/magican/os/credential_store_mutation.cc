// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/credential_store_mutation.h"

namespace magican::os {

OsAvailability CredentialStoreMutation::Availability() const {
  return OsAvailability::kUnsupported;
}

OsResult<std::optional<std::string>> CredentialStoreMutation::AuthorizeRead(
    std::string_view,
    std::string_view) {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

OsResult<void> CredentialStoreMutation::Store(std::string_view,
                                              std::string_view,
                                              std::string_view) {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

OsResult<void> CredentialStoreMutation::Delete(std::string_view,
                                               std::string_view) {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

}  // namespace magican::os
