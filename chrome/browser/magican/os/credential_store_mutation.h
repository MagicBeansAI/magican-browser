// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_CREDENTIAL_STORE_MUTATION_H_
#define CHROME_BROWSER_MAGICAN_OS_CREDENTIAL_STORE_MUTATION_H_

#include "chrome/browser/magican/os/credential_store.h"

namespace magican::os {

class CredentialStoreMutation {
 public:
  virtual ~CredentialStoreMutation() = default;
  virtual OsAvailability Availability() const;
  // May block or prompt. The owner must admit the operation first. Quiet
  // reads use CredentialStore and have no dependency on this interface.
  virtual OsResult<std::optional<std::string>> AuthorizeRead(
      std::string_view service,
      std::string_view account);
  virtual OsResult<void> Store(std::string_view service,
                               std::string_view account,
                               std::string_view value);
  virtual OsResult<void> Delete(std::string_view service,
                                std::string_view account);
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_CREDENTIAL_STORE_MUTATION_H_
