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
#include "base/values.h"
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

std::string_view TakeStringToken(std::string_view& input) {
  if (!input.starts_with('"')) {
    return {};
  }
  for (size_t index = 1; index < input.size(); ++index) {
    if (input[index] == '\\') {
      ++index;
    } else if (input[index] == '"') {
      const auto token = input.substr(0, index + 1);
      input.remove_prefix(token.size());
      return token;
    }
  }
  return {};
}

// The JSON reader validates the grammar and decodes its strings. Keep these
// original scalar tokens to read integers without a double round-trip and
// reject duplicate fields that the dictionary would otherwise merge.
std::optional<std::array<std::string_view, kFields.size()>> ReadScalarTokens(
    std::string_view valid_json) {
  auto input = base::TrimWhitespaceASCII(valid_json, base::TRIM_ALL);
  std::array<std::string_view, kFields.size()> fields{};
  while (input.starts_with('{') || input.starts_with(',')) {
    input.remove_prefix(1);
    input = base::TrimWhitespaceASCII(input, base::TRIM_LEADING);
    const auto key =
        base::JSONReader::Read(TakeStringToken(input), base::JSON_PARSE_RFC);
    if (!key || !key->is_string()) {
      return std::nullopt;
    }
    const auto found = std::ranges::find(kFields, key->GetString());
    if (found == kFields.end()) {
      return std::nullopt;
    }
    auto& field = fields[static_cast<size_t>(found - kFields.begin())];
    input = base::TrimWhitespaceASCII(input, base::TRIM_LEADING);
    if (!field.empty() || !input.starts_with(':')) {
      return std::nullopt;
    }
    input.remove_prefix(1);
    input = base::TrimWhitespaceASCII(input, base::TRIM_LEADING);
    if (input.starts_with('"')) {
      field = TakeStringToken(input);
    } else {
      const auto end = input.find_first_of(",}");
      if (end == std::string_view::npos) {
        return std::nullopt;
      }
      field = base::TrimWhitespaceASCII(input.substr(0, end), base::TRIM_ALL);
      input.remove_prefix(end);
    }
    input = base::TrimWhitespaceASCII(input, base::TRIM_LEADING);
  }
  return input == "}" ? std::optional(fields) : std::nullopt;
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
  const auto tokens = ReadScalarTokens(body);
  uint64_t generation = 0;
  int64_t issued = 0;
  int64_t expires = 0;
  if (!schema || *schema != kSchema || !nonce || !Token(*nonce, 192) ||
      !identity || !Digest(*identity) ||
      (latest && !latest->is_none() && !latest->is_string()) || !tokens ||
      !base::StringToUint64((*tokens)[3], &generation) ||
      !base::StringToInt64((*tokens)[5], &issued) ||
      !base::StringToInt64((*tokens)[6], &expires)) {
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

}  // namespace magican::apps_owner
