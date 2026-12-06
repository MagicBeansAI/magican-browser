// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_owner_status.h"

#include <algorithm>
#include <array>
#include <utility>

#include "base/json/json_reader.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/apps_owner/android_authority_document.h"
#include "chrome/browser/magican/apps_owner/android_authority_store.h"
#include "chrome/browser/magican/apps_owner/closed_object_json.h"
#include "chrome/browser/magican/apps_owner/desktop_identity.h"
#include "chrome/browser/magican/credential/credential_policy.h"

namespace magican::apps_owner {
namespace {

constexpr std::string_view kSchema = "magician.android-apps-owner.v1";
constexpr std::string_view kSignatureDomain =
    "magician.android-apps-owner.status-receipt.v1";
constexpr size_t kMaxChallengeBytes = 4096;
constexpr int64_t kMaxChallengeLifetimeMs = 30000;
constexpr std::array<std::string_view, 7> kFields = {
    "schema",
    "challenge_nonce",
    "desktop_identity_digest",
    "known_owner_generation",
    "known_latest_receipt_digest",
    "issued_at_ms",
    "expires_at_ms",
};

bool Digest(std::string_view value) {
  return value.size() == 71 && value.starts_with("blake3:") &&
         base::ContainsOnlyChars(value.substr(7), "0123456789abcdef");
}

bool Token(std::string_view value, size_t maximum) {
  return !value.empty() && value.size() <= maximum &&
         std::ranges::all_of(value, [](char ch) {
           return base::IsAsciiAlphaNumeric(ch) ||
                  std::string_view("_-.:/@#").find(ch) !=
                      std::string_view::npos;
         });
}

bool HighWater(uint64_t generation, const std::optional<std::string>& digest) {
  return (generation == 0) == !digest && (!digest || Digest(*digest));
}

std::string NullableDigest(const std::optional<std::string>& digest) {
  return digest ? base::StrCat({"\"", *digest, "\""}) : "null";
}

std::string ChallengeDigest(const AndroidOwnerStatusChallenge& challenge) {
  const std::string material = base::StrCat(
      {R"(["magician.android-apps-owner.status-challenge.v1",{"schema":")",
       kSchema, R"(","challenge_nonce":")", challenge.challenge_nonce,
       R"(","desktop_identity_digest":")", challenge.desktop_identity_digest,
       R"(","known_owner_generation":)",
       base::NumberToString(challenge.known_owner_generation),
       R"(,"known_latest_receipt_digest":)",
       NullableDigest(challenge.known_latest_receipt_digest),
       R"(,"issued_at_ms":)", base::NumberToString(challenge.issued_at_ms),
       R"(,"expires_at_ms":)", base::NumberToString(challenge.expires_at_ms),
       "}]"});
  return base::StrCat({"blake3:", credential::Blake3DocumentHex(material)});
}

std::optional<AndroidOwnerHighWater> ReadAuthorityHighWater(
    const OwnerStore& owner,
    const DesktopIdentityKey& identity,
    int64_t now_ms) {
  const auto store =
      AndroidAuthorityStore::Open(owner, identity.metadata().fingerprint);
  if (!store) {
    return std::nullopt;
  }
  std::optional<AndroidOwnerHighWater> high_water;
  const auto recovered = store->Recover(
      [&](std::string_view document, uint64_t generation) {
        high_water = VerifyAndroidAuthorityDocument(
            document, generation, identity.metadata(), now_ms);
        return high_water.has_value();
      },
      /*trusted_settings_confirmation=*/false);
  if (!recovered.has_value() || (*recovered && !high_water)) {
    return std::nullopt;
  }
  return high_water.value_or(AndroidOwnerHighWater{0, std::nullopt});
}

}  // namespace

std::optional<AndroidOwnerStatusChallenge> ParseAndroidOwnerStatusChallenge(
    std::string_view body) {
  if (body.empty() || body.size() > kMaxChallengeBytes) {
    return std::nullopt;
  }
  const auto request = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  if (!request) {
    return std::nullopt;
  }
  const auto* schema = request->FindString("schema");
  const auto* nonce = request->FindString("challenge_nonce");
  const auto* identity = request->FindString("desktop_identity_digest");
  const auto* latest = request->Find("known_latest_receipt_digest");
  std::array<std::string_view, kFields.size()> tokens{};
  uint64_t generation = 0;
  int64_t issued = 0;
  int64_t expires = 0;
  if (!schema || *schema != kSchema || !nonce || !Token(*nonce, 192) ||
      !identity || !Digest(*identity) ||
      (latest && !latest->is_none() && !latest->is_string()) ||
      !ReadClosedObjectTokens(body, kFields, tokens) ||
      !base::StringToUint64(tokens[3], &generation) ||
      !base::StringToInt64(tokens[5], &issued) ||
      !base::StringToInt64(tokens[6], &expires)) {
    return std::nullopt;
  }
  const auto last = latest && latest->is_string()
                        ? std::optional(latest->GetString())
                        : std::nullopt;
  if (!HighWater(generation, last)) {
    return std::nullopt;
  }
  return AndroidOwnerStatusChallenge{*nonce, *identity, generation,
                                     last,   issued,    expires};
}

std::optional<std::string> internal::AndroidOwnerStatusSigningBytes(
    const AndroidOwnerStatusChallenge& challenge,
    const AndroidOwnerHighWater& high_water,
    std::string_view expected_identity,
    std::string_view identity_key_id,
    int64_t now_ms) {
  if (challenge.issued_at_ms < 0 || now_ms < challenge.issued_at_ms ||
      challenge.expires_at_ms <= now_ms ||
      challenge.expires_at_ms - challenge.issued_at_ms >
          kMaxChallengeLifetimeMs ||
      !Token(challenge.challenge_nonce, 192) ||
      !Digest(challenge.desktop_identity_digest) ||
      challenge.desktop_identity_digest != expected_identity ||
      !HighWater(challenge.known_owner_generation,
                 challenge.known_latest_receipt_digest) ||
      !HighWater(high_water.generation, high_water.latest_receipt_digest) ||
      !Token(identity_key_id, 96)) {
    return std::nullopt;
  }
  return base::StrCat(
      {R"([")", kSignatureDomain, R"(",{"schema":")", kSchema,
       R"(","challenge_digest":")", ChallengeDigest(challenge),
       R"(","desktop_identity_digest":")", expected_identity,
       R"(","owner_generation":)", base::NumberToString(high_water.generation),
       R"(,"latest_receipt_digest":)",
       NullableDigest(high_water.latest_receipt_digest), R"(,"signed_at_ms":)",
       base::NumberToString(now_ms), R"(,"desktop_identity_key_id":")",
       identity_key_id, R"("}])"});
}

std::optional<std::string> SignAndroidOwnerStatus(
    const AndroidOwnerStatusChallenge& challenge,
    const AndroidOwnerHighWater& high_water,
    const DesktopIdentityKey& identity,
    int64_t now_ms) {
  const auto& metadata = identity.metadata();
  const auto material = internal::AndroidOwnerStatusSigningBytes(
      challenge, high_water, metadata.fingerprint, metadata.key_id, now_ms);
  if (!material) {
    return std::nullopt;
  }
  const auto signature = identity.SignCanonical(*material);
  if (signature.empty()) {
    return std::nullopt;
  }
  std::string_view object(*material);
  object.remove_prefix(kSignatureDomain.size() + 4);
  object.remove_suffix(2);
  return base::StrCat(
      {object, R"(,"desktop_identity_signature_hex":")", signature, R"("})"});
}

std::optional<std::string> ReadAndroidOwnerStatus(const OwnerStore& owner,
                                                  std::string_view body) {
  const auto challenge = ParseAndroidOwnerStatusChallenge(body);
  const int64_t now_ms = base::Time::Now().InMillisecondsSinceUnixEpoch();
  if (!challenge || challenge->issued_at_ms < 0 ||
      challenge->issued_at_ms > now_ms || challenge->expires_at_ms <= now_ms ||
      challenge->expires_at_ms - challenge->issued_at_ms >
          kMaxChallengeLifetimeMs) {
    return std::nullopt;
  }
  const auto identity =
      DesktopIdentityKey::Load(owner, /*trusted_settings_confirmation=*/false);
  if (!identity ||
      challenge->desktop_identity_digest != identity->metadata().fingerprint) {
    return std::nullopt;
  }
  const auto high_water = ReadAuthorityHighWater(owner, *identity, now_ms);
  if (!high_water) {
    return std::nullopt;
  }
  return SignAndroidOwnerStatus(*challenge, *high_water, *identity,
                                base::Time::Now().InMillisecondsSinceUnixEpoch());
}

base::DictValue ReadAndroidAuthoritySettings() {
  const auto owner = OwnerStore::OpenForBrowser();
  if (!owner) {
    return base::DictValue()
        .Set("ok", false)
        .Set("error", "The browser Apps owner is unavailable or busy.");
  }
  const auto identity =
      DesktopIdentityKey::Load(*owner, /*trusted_settings_confirmation=*/false);
  const auto high_water =
      identity ? ReadAuthorityHighWater(
                     *owner, *identity, base::Time::Now().InMillisecondsSinceUnixEpoch())
               : std::nullopt;
  if (!high_water) {
    return base::DictValue()
        .Set("ok", false)
        .Set("error", "The Android authority on this Mac could not be verified.");
  }
  return base::DictValue()
      .Set("ok", true)
      .Set("desktopIdentityDigest", identity->metadata().fingerprint)
      .Set("ownerGeneration", base::NumberToString(high_water->generation));
}

}  // namespace magican::apps_owner
