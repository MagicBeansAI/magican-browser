// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_DESKTOP_IDENTITY_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_DESKTOP_IDENTITY_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/types/expected.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"
#include "crypto/keypair.h"

namespace magican::apps_owner {

// Imports the Ring PKCS#8 v2 key used by Desktop and verifies its embedded
// public key against the private seed. This decoder never accesses Keychain.
std::optional<crypto::keypair::PrivateKey> DecodeLegacyDesktopIdentity(
    std::string_view encoded);

struct DesktopIdentityMetadata {
  std::string key_id;
  std::string public_key_hex;
  std::string fingerprint;
};

struct DesktopIdentityApproval {
  std::string_view code_digest;
  int64_t expires_at_ms;
};

struct DesktopIdentityAttestation {
  std::string challenge_json;
  std::string attestation_json;
};

class DesktopIdentityKey {
 public:
  ~DesktopIdentityKey();
  DesktopIdentityKey(DesktopIdentityKey&&);
  DesktopIdentityKey& operator=(DesktopIdentityKey&&) = delete;

  // Call on the owner's blocking sequence. Only an exact trusted Settings
  // confirmation may allow UI or initialize a missing identity.
  static base::expected<DesktopIdentityKey, StoreError> Load(
      const OwnerStore& owner,
      bool trusted_settings_confirmation);

  const DesktopIdentityMetadata& metadata() const { return metadata_; }

  // Bytes must come from the typed canonical receipt encoder. This method
  // has no socket or Settings binding and never returns the private key.
  std::string SignCanonical(std::string_view canonical) const;

 private:
  DesktopIdentityKey(base::ScopedFD lease,
                     crypto::keypair::PrivateKey key,
                     DesktopIdentityMetadata metadata);

  base::ScopedFD lease_;
  crypto::keypair::PrivateKey key_;
  DesktopIdentityMetadata metadata_;
};

// The caller supplies the unconsumed approval created by trusted Settings
// and commits the returned challenge/attestation pair before exposing it.
std::optional<DesktopIdentityAttestation> AttestDesktopIdentity(
    std::string_view challenge_json,
    const DesktopIdentityApproval& approval,
    std::string_view host_identity_digest,
    const DesktopIdentityKey& identity,
    int64_t now_ms);

namespace internal {

struct DesktopIdentityAttestationBytes {
  std::string challenge_json;
  std::string unsigned_json;
  std::string signing_bytes;
};

std::optional<DesktopIdentityAttestationBytes>
PrepareDesktopIdentityAttestation(std::string_view challenge_json,
                                  const DesktopIdentityApproval& approval,
                                  std::string_view host_identity_digest,
                                  const DesktopIdentityMetadata& identity,
                                  int64_t now_ms);

}  // namespace internal

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_DESKTOP_IDENTITY_H_
