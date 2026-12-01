// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_AUTHORITY_STORE_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_AUTHORITY_STORE_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"

namespace magican::apps_owner {

struct AndroidAnchorPoint {
  uint64_t generation;
  std::string document_digest;

  bool operator==(const AndroidAnchorPoint&) const = default;
};

struct AndroidAnchor {
  std::string desktop_identity_digest;
  std::optional<AndroidAnchorPoint> committed;
  std::optional<AndroidAnchorPoint> pending;

  bool operator==(const AndroidAnchor&) const = default;
};

// The versioned Desktop Keychain envelope retains unquoted, full-width
// generation integers. Decode the exact legacy serialization without
// converting integers through a double.
std::optional<AndroidAnchor> DecodeAndroidAnchor(std::string_view encoded);
std::string EncodeAndroidAnchor(const AndroidAnchor& anchor);
std::string AndroidAuthorityDocumentDigest(std::string_view document);
std::string AndroidOwnerAnchorAccount(
    const base::FilePath& canonical_directory);

struct AndroidAuthorityDocument {
  uint64_t generation;
  std::string json;
};

// Storage for the signed owner authority. Only the typed owner supplies
// VerifyDocument, which validates the complete receipt chain, identity and
// generation. Keychain and disk operations run on the same blocking sequence
// as the acquired OwnerStore and never export the anchor.
class AndroidAuthorityStore {
 public:
  using VerifyDocument =
      base::FunctionRef<bool(std::string_view, uint64_t generation)>;

  ~AndroidAuthorityStore();
  AndroidAuthorityStore(AndroidAuthorityStore&&);
  AndroidAuthorityStore& operator=(AndroidAuthorityStore&&) = delete;

  static base::expected<AndroidAuthorityStore, StoreError> Open(
      const OwnerStore& owner,
      std::string_view desktop_identity_digest);

  base::expected<std::optional<AndroidAuthorityDocument>, StoreError> Recover(
      VerifyDocument verify,
      bool trusted_settings_confirmation) const;
  base::expected<void, StoreError> Commit(
      std::string_view next,
      uint64_t generation,
      VerifyDocument verify,
      bool trusted_settings_confirmation) const;

 private:
  AndroidAuthorityStore(base::ScopedFD lease,
                        StateDirectory directory,
                        std::string account,
                        std::string desktop_identity_digest);

  base::ScopedFD lease_;
  StateDirectory directory_;
  std::string account_;
  std::string desktop_identity_digest_;
};

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_AUTHORITY_STORE_H_
