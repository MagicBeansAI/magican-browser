// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_STORE_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_STORE_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"

namespace magican::apps_owner {

struct MacosPairingFloor {
  std::string host_identity_digest;
  uint64_t generation;
  uint64_t tcc_epoch;
};

struct MacosPairingDocument {
  std::string json;
  std::string digest;
  MacosPairingFloor floor;
};

// Adapter for Desktop's v3 pairing document. Use on the native owner's
// blocking sequence. Verify must validate the closed format and exact signed
// transitions before returning the preserved, full-width generation floors.
class MacosPairingStore {
 public:
  using Verify =
      base::FunctionRef<std::optional<MacosPairingFloor>(std::string_view)>;

  ~MacosPairingStore();
  MacosPairingStore(MacosPairingStore&&);
  MacosPairingStore& operator=(MacosPairingStore&&) = delete;

  static base::expected<MacosPairingStore, StoreError> Open(
      const OwnerStore& owner);

  base::expected<std::optional<MacosPairingDocument>, StoreError> Load(
      Verify verify) const;

  // A transition uses the digest it reviewed. This also applies to Settings
  // confirmations that waited for the user before submitting the transition.
  base::expected<MacosPairingDocument, StoreError> Replace(
      std::optional<std::string_view> previous_digest,
      std::string_view next_json,
      Verify verify,
      bool trusted_settings_initialization = false) const;

 private:
  MacosPairingStore(base::ScopedFD lease, StateDirectory directory);

  base::ScopedFD lease_;
  StateDirectory directory_;
};

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_STORE_H_
