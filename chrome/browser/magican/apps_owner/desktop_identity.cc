// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/desktop_identity.h"

#include <stdint.h>

#include <algorithm>
#include <array>
#include <utility>

#include "base/base64.h"
#include "base/containers/span.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "crypto/secure_util.h"
#include "crypto/sign.h"

namespace magican::apps_owner {
namespace {

constexpr char kIdentityAccount[] = "ed25519-pkcs8-v1";
constexpr size_t kMaxIdentityItem = 256;
constexpr size_t kMaxCanonicalReceipt = 2304 * 1024;
constexpr size_t kKeySize = 32;
// Ring emits OneAsymmetricKey with an Ed25519 seed and an IMPLICIT public
// BIT STRING. Reproduce this envelope so Desktop can read browser-created keys.
constexpr std::array<uint8_t, 16> kPkcs8Header = {
    0x30, 0x51, 0x02, 0x01, 0x01, 0x30, 0x05, 0x06,
    0x03, 0x2b, 0x65, 0x70, 0x04, 0x22, 0x04, 0x20};
constexpr std::array<uint8_t, 3> kPublicHeader = {0x81, 0x21, 0x00};
constexpr size_t kPublicHeaderOffset = kPkcs8Header.size() + kKeySize;
constexpr size_t kPublicOffset = kPublicHeaderOffset + kPublicHeader.size();
constexpr size_t kPkcs8Size = kPublicOffset + kKeySize;

std::string EncodeLegacyDesktopIdentity(
    const crypto::keypair::PrivateKey& key) {
  std::array<uint8_t, kPkcs8Size> der;
  auto bytes = base::span(der);
  auto seed = key.ToEd25519PrivateKey();
  bytes.first<kPkcs8Header.size()>().copy_from(kPkcs8Header);
  bytes.subspan<kPkcs8Header.size(), kKeySize>().copy_from(seed);
  bytes.subspan<kPublicHeaderOffset, kPublicHeader.size()>().copy_from(
      kPublicHeader);
  const auto public_key = key.ToEd25519PublicKey();
  bytes.last<kKeySize>().copy_from(public_key);
  auto encoded = base::Base64Encode(bytes);
  crypto::SecureZeroBuffer(der);
  crypto::SecureZeroBuffer(seed);
  return encoded;
}

std::optional<DesktopIdentityMetadata> Describe(
    const crypto::keypair::PrivateKey& key) {
  const auto public_key = key.ToEd25519PublicKey();
  const auto public_hex = base::HexEncodeLower(public_key);
  const auto key_digest = credential::Blake3Hex(public_hex);
  if (key_digest.empty()) {
    return std::nullopt;
  }
  const auto key_id = base::StrCat({"desktop-identity:", key_digest});
  base::ListValue fields;
  fields.Append("magician.app-macos-desktop-identity.v1");
  fields.Append(key_id);
  fields.Append(public_hex);
  const auto canonical = base::WriteJson(fields);
  if (!canonical) {
    return std::nullopt;
  }
  const auto fingerprint = credential::Blake3Hex(*canonical);
  if (fingerprint.empty()) {
    return std::nullopt;
  }
  return DesktopIdentityMetadata{key_id, public_hex,
                                 base::StrCat({"blake3:", fingerprint})};
}

}  // namespace

std::optional<crypto::keypair::PrivateKey> DecodeLegacyDesktopIdentity(
    std::string_view encoded) {
  if (encoded.empty() || encoded.size() > kMaxIdentityItem) {
    return std::nullopt;
  }
  auto der = base::Base64Decode(encoded);
  if (!der) {
    return std::nullopt;
  }
  std::optional<crypto::keypair::PrivateKey> result;
  if (der->size() == kPkcs8Size) {
    const auto bytes = base::span(*der);
    if (std::ranges::equal(bytes.first<kPkcs8Header.size()>(), kPkcs8Header) &&
        std::ranges::equal(
            bytes.subspan<kPublicHeaderOffset, kPublicHeader.size()>(),
            kPublicHeader)) {
      auto key = crypto::keypair::PrivateKey::FromEd25519PrivateKey(
          bytes.subspan<kPkcs8Header.size(), kKeySize>());
      if (std::ranges::equal(bytes.last<kKeySize>(),
                             key.ToEd25519PublicKey())) {
        result.emplace(std::move(key));
      }
    }
  }
  if (!der->empty()) {
    crypto::SecureZeroBuffer(*der);
  }
  return result;
}

DesktopIdentityKey::DesktopIdentityKey(base::ScopedFD lease,
                                       crypto::keypair::PrivateKey key,
                                       DesktopIdentityMetadata metadata)
    : lease_(std::move(lease)),
      key_(std::move(key)),
      metadata_(std::move(metadata)) {}

DesktopIdentityKey::~DesktopIdentityKey() = default;
DesktopIdentityKey::DesktopIdentityKey(DesktopIdentityKey&&) = default;

base::expected<DesktopIdentityKey, StoreError> DesktopIdentityKey::Load(
    const OwnerStore& owner,
    bool trusted_settings_confirmation) {
  auto lease = owner.HoldLease();
  if (!lease.is_valid()) {
    return base::unexpected(StoreError::kUnavailable);
  }
  auto item = credential::CopyGenericPassword(credential::kMacosIdentityService,
                                              kIdentityAccount,
                                              trusted_settings_confirmation);
  if (!item) {
    return base::unexpected(StoreError::kUnavailable);
  }
  std::optional<crypto::keypair::PrivateKey> key;
  if (*item) {
    key = DecodeLegacyDesktopIdentity(**item);
    crypto::SecureZeroBuffer(base::as_writable_byte_span(**item));
    if (!key) {
      return base::unexpected(StoreError::kInvalid);
    }
  } else {
    if (!trusted_settings_confirmation) {
      return base::unexpected(StoreError::kUnavailable);
    }
    key.emplace(crypto::keypair::PrivateKey::GenerateEd25519());
    auto encoded = EncodeLegacyDesktopIdentity(*key);
    const bool stored = credential::StoreGenericPassword(
        credential::kMacosIdentityService, kIdentityAccount, encoded,
        /*allow_ui=*/true);
    crypto::SecureZeroBuffer(base::as_writable_byte_span(encoded));
    if (!stored) {
      return base::unexpected(StoreError::kUnavailable);
    }
  }
  auto metadata = Describe(*key);
  if (!metadata) {
    return base::unexpected(StoreError::kInvalid);
  }
  return DesktopIdentityKey(std::move(lease), std::move(*key),
                            std::move(*metadata));
}

std::string DesktopIdentityKey::SignCanonical(
    std::string_view canonical) const {
  if (!lease_.is_valid() || canonical.empty() ||
      canonical.size() > kMaxCanonicalReceipt) {
    return {};
  }
  const auto signature = crypto::sign::Sign(crypto::sign::ED25519, key_,
                                            base::as_byte_span(canonical));
  return base::HexEncodeLower(signature);
}

}  // namespace magican::apps_owner
