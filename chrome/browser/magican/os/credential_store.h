// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_CREDENTIAL_STORE_H_
#define CHROME_BROWSER_MAGICAN_OS_CREDENTIAL_STORE_H_

#include <optional>
#include <string>
#include <string_view>

#include "chrome/browser/magican/os/os_capability.h"

namespace magican::os {

class CredentialStore {
 public:
  virtual ~CredentialStore() = default;
  virtual OsAvailability Availability() const;
  // May block. Quiet read only. A missing item is a successful nullopt.
  // The adapter owns the process-specific service allowlist.
  virtual OsResult<std::optional<std::string>> Read(
      std::string_view service,
      std::string_view account) const;
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_CREDENTIAL_STORE_H_
