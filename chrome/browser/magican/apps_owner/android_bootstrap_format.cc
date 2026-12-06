// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_bootstrap_format.h"

#include <algorithm>
#include <array>
#include <utility>

#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/numerics/byte_conversions.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "chrome/browser/magican/apps_owner/android_owner_status.h"
#include "chrome/browser/magican/apps_owner/closed_object_json.h"
#include "chrome/browser/magican/apps_owner/desktop_identity.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "crypto/keypair.h"
#include "crypto/sign.h"

namespace magican::apps_owner {
namespace {

constexpr std::string_view kSchema = "magician.android-apps-owner.v1";
constexpr int64_t kLifetime = 30000;
constexpr int64_t kClockSkew = 5000;

constexpr auto kNonceFields = std::to_array<std::string_view>(
    {"schema", "bootstrap_nonce", "issued_at_ms", "expires_at_ms"});
constexpr auto kRequestFields = std::to_array<std::string_view>(
    {"bootstrap", "desktop_identity_key_id", "desktop_identity_public_key_hex",
     "desktop_identity_digest", "owner_approval_code_digest"});
constexpr auto kCompletionFields =
    std::to_array<std::string_view>({"challenge", "attestation"});
constexpr auto kAttestationFields = std::to_array<std::string_view>(
    {"schema", "desktop_identity_key_id", "desktop_identity_public_key_hex",
     "challenge_digest", "host_identity_digest", "attested_at_ms",
     "signature_hex"});
constexpr auto kStatusFields = std::to_array<std::string_view>(
    {"schema", "desktop_identity_key_id", "desktop_identity_public_key_hex",
     "desktop_identity_digest", "desktop_identity_attestation_digest",
     "host_identity_digest", "pinned_at_ms"});

std::string Digest(std::string_view json) {
  return base::StrCat({"blake3:", credential::Blake3DocumentHex(json)});
}

std::string DomainDigest(std::string_view domain, std::string_view json) {
  return Digest(base::StrCat({R"([")", domain, R"(",)", json, "]"}));
}

bool IsDigest(std::string_view value) {
  return value.size() == 71 && value.starts_with("blake3:") &&
         base::ContainsOnlyChars(value.substr(7), "0123456789abcdef");
}

bool IsNonce(std::string_view value) {
  return !value.empty() && value.size() <= 192 &&
         std::ranges::all_of(value, [](char ch) {
           return base::IsAsciiAlphaNumeric(ch) ||
                  std::string_view("_-.:/@#").contains(ch);
         });
}

template <size_t N>
struct Fields {
  base::DictValue parsed;
  std::array<std::string_view, N> raw;

  std::string_view Text(std::string_view name) const {
    const auto* value = parsed.FindString(name);
    return value ? std::string_view(*value) : std::string_view();
  }

  static std::optional<Fields> Decode(
      std::string_view json,
      const std::array<std::string_view, N>& names) {
    auto parsed = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
    std::array<std::string_view, N> raw{};
    if (!parsed || !ReadClosedObjectTokens(json, names, raw) ||
        std::ranges::any_of(raw, &std::string_view::empty)) {
      return std::nullopt;
    }
    return Fields{std::move(*parsed), raw};
  }
};

std::string EncodeObject(base::span<const std::string_view> names,
                         base::span<const std::string_view> values) {
  std::string object = "{";
  for (size_t i = 0; i < names.size(); ++i) {
    if (i) {
      object.push_back(',');
    }
    base::StrAppend(&object, {R"(")", names[i], R"(":)", values[i]});
  }
  object.push_back('}');
  return object;
}

}  // namespace

std::string AndroidBootstrapNonce::Encode() const {
  return base::StrCat(
      {R"({"schema":")", kSchema, R"(","bootstrap_nonce":")", nonce,
       R"(","issued_at_ms":)", base::NumberToString(issued_at_ms),
       R"(,"expires_at_ms":)", base::NumberToString(expires_at_ms), "}"});
}

std::string AndroidBootstrapNonce::Digest() const {
  return DomainDigest("magician.android-apps-owner.bootstrap-nonce.v1",
                      Encode());
}

std::string AndroidBootstrapRequest::Encode() const {
  return base::StrCat(
      {R"({"bootstrap":)", bootstrap.Encode(),
       R"(,"desktop_identity_key_id":")", key_id,
       R"(","desktop_identity_public_key_hex":")", public_key_hex,
       R"(","desktop_identity_digest":")", fingerprint,
       R"(","owner_approval_code_digest":")", approval_digest, R"("})"});
}

std::string AndroidBootstrapRequest::Challenge() const {
  const auto material = base::StrCat(
      {R"(["magician.android-apps-owner.bootstrap-challenge-nonce.v1",")",
       bootstrap.Digest(), R"(",")", key_id, R"(",")", public_key_hex,
       R"(",")", approval_digest, R"("])"});
  return base::StrCat(
      {R"({"schema":"magician.app-macos-desktop-identity.v1")",
       R"(,"desktop_identity_key_id":")", key_id,
       R"(","desktop_identity_public_key_hex":")", public_key_hex,
       R"(","challenge_nonce":"android-bootstrap:)",
       credential::Blake3DocumentHex(material),
       R"(","owner_approval_code_digest":")", approval_digest,
       R"(","issued_at_ms":)", base::NumberToString(bootstrap.issued_at_ms),
       R"(,"expires_at_ms":)", base::NumberToString(bootstrap.expires_at_ms), "}"});
}

AndroidBootstrapRebind MakeAndroidBootstrapRebind(
    const AndroidBootstrapNonce& nonce,
    const DesktopIdentityMetadata& identity,
    std::string_view previous_status_digest,
    const AndroidOwnerHighWater& high_water) {
  const auto latest = high_water.latest_receipt_digest
                          ? base::StrCat({R"(")", *high_water.latest_receipt_digest,
                                          R"(")"})
                          : "null";
  auto material = base::StrCat(
      {R"({"schema":")", kAndroidBootstrapSocketSchema, R"(","bootstrap":)",
       nonce.Encode(), R"(,"desktop_identity_key_id":")", identity.key_id,
       R"(","desktop_identity_digest":")", identity.fingerprint,
       R"(","previous_bootstrap_status_digest":")", previous_status_digest,
       R"(","owner_generation":)", base::NumberToString(high_water.generation),
       R"(,"latest_receipt_digest":)", latest, R"(,"issued_at_ms":)",
       base::NumberToString(nonce.issued_at_ms), R"(,"expires_at_ms":)",
       base::NumberToString(nonce.expires_at_ms), "}"});
  auto display = DomainDigest(
      "magician.android-apps-owner.bootstrap-rebind-display.v1", material);
  material.pop_back();
  base::StrAppend(&material, {R"(,"display_digest":")", display, R"("})"});
  auto digest = DomainDigest(
      "magician.android-apps-owner.bootstrap-rebind-offer.v1", material);
  return {std::move(material), std::move(digest), std::move(display),
          identity.fingerprint, high_water.generation,
          high_water.latest_receipt_digest};
}

std::optional<AndroidBootstrapRebind> VerifyAndroidBootstrapRebind(
    std::string_view json,
    const AndroidBootstrapNonce& nonce,
    const DesktopIdentityMetadata& identity,
    const AndroidOwnerHighWater& high_water,
    bool finalized_replay) {
  constexpr auto kFields = std::to_array<std::string_view>(
      {"schema", "bootstrap", "desktop_identity_key_id",
       "desktop_identity_digest", "previous_bootstrap_status_digest",
       "owner_generation", "latest_receipt_digest", "issued_at_ms",
       "expires_at_ms", "display_digest"});
  const auto fields = Fields<kFields.size()>::Decode(json, kFields);
  uint64_t generation = 0;
  if (!fields || !IsDigest(fields->Text("previous_bootstrap_status_digest")) ||
      !base::StringToUint64(fields->raw[5], &generation) ||
      generation > high_water.generation ||
      (!finalized_replay && generation != high_water.generation)) {
    return std::nullopt;
  }
  const auto latest = fields->raw[6] == "null"
                          ? std::nullopt
                          : std::optional(std::string(fields->Text("latest_receipt_digest")));
  if ((generation == 0) != !latest || (latest && !IsDigest(*latest)) ||
      (generation == high_water.generation &&
       latest != high_water.latest_receipt_digest)) {
    return std::nullopt;
  }
  // A finalized offer describes the head at its original owner confirmation.
  // The authenticated store still supplies the current lower-bound check.
  auto expected = MakeAndroidBootstrapRebind(
      nonce, identity, fields->Text("previous_bootstrap_status_digest"),
      AndroidOwnerHighWater{generation, latest});
  if (expected.json != EncodeObject(kFields, fields->raw)) {
    return std::nullopt;
  }
  return expected;
}

bool CanExpireUnspentAndroidBootstrap(const AndroidBootstrapNonce& nonce,
                                      bool has_retained_completion,
                                      int64_t now_ms) {
  return !has_retained_completion && nonce.expires_at_ms <= now_ms;
}

std::string AndroidMissingBootstrapDigest(
    const DesktopIdentityMetadata& identity,
    const AndroidOwnerHighWater& high_water) {
  using namespace std::literals;
  credential::Blake3Hasher hash;
  hash.Update(base::as_byte_span("magician.desktop.android-owner-missing-bootstrap.v1\0"sv));
  for (std::string_view bytes : {std::string_view(identity.fingerprint),
                                 high_water.latest_receipt_digest
                                     ? std::string_view(*high_water.latest_receipt_digest)
                                     : std::string_view()}) {
    hash.Update(base::U64ToLittleEndian(bytes.size()));
    hash.Update(base::as_byte_span(bytes));
  }
  hash.Update(base::U64ToLittleEndian(high_water.generation));
  const std::array<uint8_t, 1> present{
      static_cast<uint8_t>(high_water.latest_receipt_digest.has_value())};
  hash.Update(present);
  return base::StrCat({"blake3:", hash.FinalHex()});
}

std::optional<AndroidBootstrapNonce> DecodeAndroidBootstrapNonce(
    std::string_view json,
    int64_t now_ms) {
  const auto fields = Fields<kNonceFields.size()>::Decode(json, kNonceFields);
  int64_t issued = 0;
  int64_t expires = 0;
  if (now_ms < 0 || !fields || fields->Text("schema") != kSchema ||
      !IsNonce(fields->Text("bootstrap_nonce")) ||
      !base::StringToInt64(fields->raw[2], &issued) ||
      !base::StringToInt64(fields->raw[3], &expires) ||
      issued < 0 || expires <= issued || expires - issued > kLifetime ||
      (issued > now_ms && issued - now_ms > kClockSkew)) {
    return std::nullopt;
  }
  return AndroidBootstrapNonce{std::string(fields->Text("bootstrap_nonce")),
                               issued, expires};
}

std::optional<AndroidBootstrapRequest> DecodeAndroidBootstrapRequest(
    std::string_view json,
    const DesktopIdentityMetadata& identity,
    int64_t now_ms) {
  const auto fields = Fields<kRequestFields.size()>::Decode(json, kRequestFields);
  if (!fields ||
      fields->Text("desktop_identity_key_id") != identity.key_id ||
      fields->Text("desktop_identity_public_key_hex") != identity.public_key_hex ||
      fields->Text("desktop_identity_digest") != identity.fingerprint ||
      !IsDigest(fields->Text("owner_approval_code_digest"))) {
    return std::nullopt;
  }
  auto bootstrap = DecodeAndroidBootstrapNonce(fields->raw[0], now_ms);
  if (!bootstrap) {
    return std::nullopt;
  }
  return AndroidBootstrapRequest{
      std::move(*bootstrap), identity.key_id, identity.public_key_hex,
      identity.fingerprint, std::string(fields->Text("owner_approval_code_digest"))};
}

std::optional<VerifiedAndroidBootstrapCompletion>
VerifyAndroidBootstrapCompletion(const AndroidBootstrapRequest& request,
                                 std::string_view completion,
                                 const DesktopIdentityMetadata& identity,
                                 int64_t now_ms) {
  const auto fields =
      Fields<kCompletionFields.size()>::Decode(completion, kCompletionFields);
  if (!fields || fields->raw[0] != request.Challenge()) {
    return std::nullopt;
  }
  const auto attestation = Fields<kAttestationFields.size()>::Decode(
      fields->raw[1], kAttestationFields);
  int64_t signed_at = 0;
  if (now_ms < 0 || !attestation ||
      !base::StringToInt64(attestation->raw[5], &signed_at) ||
      signed_at < 0 || (signed_at > now_ms && signed_at - now_ms > kClockSkew)) {
    return std::nullopt;
  }
  const auto host = attestation->Text("host_identity_digest");
  const auto material = internal::PrepareDesktopIdentityAttestation(
      fields->raw[0], {request.approval_digest, request.bootstrap.expires_at_ms},
      host, identity, signed_at);
  std::array<uint8_t, 32> public_key{};
  std::array<uint8_t, 64> signature{};
  if (!material ||
      EncodeObject(base::span(kAttestationFields).first<6>(),
                   base::span(attestation->raw).first<6>()) !=
          material->unsigned_json ||
      !base::HexStringToSpan(identity.public_key_hex, public_key) ||
      !base::HexStringToSpan(attestation->Text("signature_hex"), signature) ||
      !crypto::sign::Verify(
          crypto::sign::ED25519,
          crypto::keypair::PublicKey::FromEd25519PublicKey(public_key),
          base::as_byte_span(material->signing_bytes), signature)) {
    return std::nullopt;
  }
  return VerifiedAndroidBootstrapCompletion{
      std::string(host), Digest(EncodeObject(kAttestationFields, attestation->raw)),
      signed_at};
}

std::optional<std::string> VerifyAndroidBootstrapFinalized(
    std::string_view status,
    const AndroidBootstrapRequest& request,
    const VerifiedAndroidBootstrapCompletion& completion,
    int64_t now_ms) {
  const auto fields = Fields<kStatusFields.size()>::Decode(status, kStatusFields);
  int64_t pinned_at = 0;
  if (now_ms < 0 || !fields || fields->Text("schema") != kSchema ||
      fields->Text("desktop_identity_key_id") != request.key_id ||
      fields->Text("desktop_identity_public_key_hex") != request.public_key_hex ||
      fields->Text("desktop_identity_digest") != request.fingerprint ||
      fields->Text("desktop_identity_attestation_digest") !=
          completion.attestation_digest ||
      fields->Text("host_identity_digest") != completion.host_digest ||
      !base::StringToInt64(fields->raw[6], &pinned_at) ||
      pinned_at < completion.signed_at_ms ||
      (pinned_at > now_ms && pinned_at - now_ms > kClockSkew)) {
    return std::nullopt;
  }
  return DomainDigest("magician.android-apps-owner.bootstrap-status.v1",
                      EncodeObject(kStatusFields, fields->raw));
}

}  // namespace magican::apps_owner
