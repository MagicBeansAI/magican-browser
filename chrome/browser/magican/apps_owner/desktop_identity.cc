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
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "chrome/browser/magican/apps_owner/closed_object_json.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "crypto/secure_util.h"
#include "crypto/sign.h"

namespace magican::apps_owner {
namespace {

constexpr std::string_view kIdentitySchema =
    "magician.app-macos-desktop-identity.v1";
constexpr std::string_view kAttestationDomain =
    "magician.app-macos-desktop-identity.attestation.v1";
constexpr std::string_view kLowerHex = "0123456789abcdef";
constexpr size_t kMaxChallengeBytes = 4096;
constexpr int64_t kMaxChallengeLifetimeMs = 30000;
constexpr std::array<std::string_view, 7> kChallengeFields = {
    "schema",
    "desktop_identity_key_id",
    "desktop_identity_public_key_hex",
    "challenge_nonce",
    "owner_approval_code_digest",
    "issued_at_ms",
    "expires_at_ms",
};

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
  fields.Append(kIdentitySchema);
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

bool IsDigest(std::string_view value) {
  return value.starts_with("blake3:") && value.size() == 71 &&
         base::ContainsOnlyChars(value.substr(7), kLowerHex);
}

bool IsToken(std::string_view value, size_t limit) {
  return !value.empty() && value.size() <= limit &&
         std::ranges::all_of(value, [](char ch) {
           return base::IsAsciiAlphaNumeric(ch) ||
                  std::string_view("_-.:/@#").find(ch) !=
                      std::string_view::npos;
         });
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
  if (!item.has_value()) {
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

std::optional<internal::DesktopIdentityAttestationBytes>
internal::PrepareDesktopIdentityAttestation(
    std::string_view challenge_json,
    const DesktopIdentityApproval& approval,
    std::string_view host_identity_digest,
    const DesktopIdentityMetadata& identity,
    int64_t now_ms) {
  if (challenge_json.empty() || challenge_json.size() > kMaxChallengeBytes ||
      now_ms < 0 || approval.expires_at_ms <= now_ms ||
      !IsDigest(approval.code_digest) || !IsDigest(host_identity_digest) ||
      !IsToken(identity.key_id, 96) || identity.public_key_hex.size() != 64 ||
      !base::ContainsOnlyChars(identity.public_key_hex, kLowerHex) ||
      base::ContainsOnlyChars(identity.public_key_hex, "0")) {
    return std::nullopt;
  }
  const auto request =
      base::JSONReader::ReadDict(challenge_json, base::JSON_PARSE_RFC);
  std::array<std::string_view, kChallengeFields.size()> tokens{};
  if (!request ||
      !ReadClosedObjectTokens(challenge_json, kChallengeFields, tokens)) {
    return std::nullopt;
  }
  const auto* schema = request->FindString("schema");
  const auto* key_id = request->FindString("desktop_identity_key_id");
  const auto* public_key =
      request->FindString("desktop_identity_public_key_hex");
  const auto* nonce = request->FindString("challenge_nonce");
  const auto* code_digest = request->FindString("owner_approval_code_digest");
  int64_t issued = 0;
  int64_t expires = 0;
  if (!schema || *schema != kIdentitySchema || !key_id ||
      *key_id != identity.key_id || !public_key ||
      *public_key != identity.public_key_hex || !nonce ||
      !IsToken(*nonce, 192) || !code_digest ||
      code_digest->size() != approval.code_digest.size() ||
      !crypto::SecureMemEqual(base::as_byte_span(*code_digest),
                              base::as_byte_span(approval.code_digest)) ||
      !base::StringToInt64(tokens[5], &issued) ||
      !base::StringToInt64(tokens[6], &expires) || issued < 0 ||
      issued > now_ms || expires <= now_ms ||
      expires - issued > kMaxChallengeLifetimeMs) {
    return std::nullopt;
  }

  // These bounded fields have already been validated as literal JSON strings.
  // Preserve the field order used by serde when hashing the challenge.
  const std::string identity_prefix = base::StrCat(
      {R"({"schema":")", kIdentitySchema, R"(","desktop_identity_key_id":")",
       identity.key_id, R"(","desktop_identity_public_key_hex":")",
       identity.public_key_hex, R"(")"});
  std::string canonical_challenge = base::StrCat(
      {identity_prefix, R"(,"challenge_nonce":")", *nonce,
       R"(","owner_approval_code_digest":")", approval.code_digest,
       R"(","issued_at_ms":)", base::NumberToString(issued),
       R"(,"expires_at_ms":)", base::NumberToString(expires), "}"});
  const std::string challenge_digest =
      credential::Blake3DocumentHex(canonical_challenge);
  std::string unsigned_attestation = base::StrCat(
      {identity_prefix, R"(,"challenge_digest":"blake3:)", challenge_digest,
       R"(","host_identity_digest":")", host_identity_digest,
       R"(","attested_at_ms":)", base::NumberToString(now_ms), "}"});
  std::string signing_bytes = base::StrCat(
      {R"([")", kAttestationDomain, R"(",)", unsigned_attestation, "]"});
  return DesktopIdentityAttestationBytes{std::move(canonical_challenge),
                                         std::move(unsigned_attestation),
                                         std::move(signing_bytes)};
}

std::optional<DesktopIdentityAttestation> AttestDesktopIdentity(
    std::string_view challenge_json,
    const DesktopIdentityApproval& approval,
    std::string_view host_identity_digest,
    const DesktopIdentityKey& identity,
    int64_t now_ms) {
  auto encoded = internal::PrepareDesktopIdentityAttestation(
      challenge_json, approval, host_identity_digest, identity.metadata(),
      now_ms);
  if (!encoded) {
    return std::nullopt;
  }
  const std::string signature = identity.SignCanonical(encoded->signing_bytes);
  if (signature.empty()) {
    return std::nullopt;
  }
  encoded->unsigned_json.pop_back();
  base::StrAppend(&encoded->unsigned_json,
                  {R"(,"signature_hex":")", signature, R"("})"});
  return DesktopIdentityAttestation{std::move(encoded->challenge_json),
                                    std::move(encoded->unsigned_json)};
}

}  // namespace magican::apps_owner
