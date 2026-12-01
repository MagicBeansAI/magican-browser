// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_pairing_status.h"

#include <algorithm>
#include <array>
#include <string>

#include "base/json/json_reader.h"
#include "base/numerics/clamped_math.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "chrome/browser/magican/apps_owner/closed_object_json.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "crypto/secure_util.h"

namespace magican::apps_owner {
namespace {

constexpr std::string_view kSchema = "magician.app-macos-host-pairing.v1";
constexpr std::string_view kHex = "0123456789abcdef";
constexpr size_t kMaxStatusBytes = 4096;
constexpr int64_t kClockSkewMs = 5000;
constexpr int64_t kStatusLifetimeMs = 30000;
constexpr std::array<std::string_view, 10> kFields = {
    "schema",          "setup_id",        "generation",          "key_id",
    "proposal_digest", "approval_digest", "finalization_digest", "issued_at_ms",
    "expires_at_ms",   "signature",
};

bool IsToken(std::string_view value, size_t limit) {
  return !value.empty() && value.size() <= limit &&
         std::ranges::all_of(value, [](char ch) {
           return base::IsAsciiAlphaNumeric(ch) ||
                  std::string_view("_-.:/@#").find(ch) !=
                      std::string_view::npos;
         });
}

bool IsDigest(std::string_view value) {
  return value.starts_with("blake3:") && value.size() == 71 &&
         base::ContainsOnlyChars(value.substr(7), kHex);
}

bool MatchesOptionalDigest(const base::DictValue& request,
                           std::string_view name,
                           std::optional<std::string_view> expected) {
  const auto* field = request.Find(name);
  if (!expected) {
    return !field || field->is_none();
  }
  return IsDigest(*expected) && field && field->is_string() &&
         field->GetString() == *expected;
}

std::string NullableDigest(std::optional<std::string_view> digest) {
  return digest ? base::StrCat({"\"", *digest, "\""}) : "null";
}

}  // namespace

bool VerifyMacosPairingStatus(std::string_view body,
                              const MacosPairingStatusBinding& binding,
                              base::span<const uint8_t, 32> key,
                              int64_t now_ms) {
  if (body.empty() || body.size() > kMaxStatusBytes || now_ms < 0 ||
      binding.generation == 0 || !IsToken(binding.setup_id, 192) ||
      !IsToken(binding.key_id, 64) || !IsDigest(binding.proposal_digest) ||
      binding.approval_digest.has_value() !=
          binding.finalization_digest.has_value() ||
      std::ranges::all_of(key, [](uint8_t byte) { return byte == 0; })) {
    return false;
  }
  const auto request = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  std::array<std::string_view, kFields.size()> tokens{};
  if (!request || !ReadClosedObjectTokens(body, kFields, tokens)) {
    return false;
  }

  const auto* schema = request->FindString("schema");
  const auto* setup_id = request->FindString("setup_id");
  const auto* key_id = request->FindString("key_id");
  const auto* proposal_digest = request->FindString("proposal_digest");
  const auto* signature = request->FindString("signature");
  uint64_t generation = 0;
  int64_t issued = 0;
  int64_t expires = 0;
  if (!schema || *schema != kSchema || !setup_id ||
      *setup_id != binding.setup_id || !key_id || *key_id != binding.key_id ||
      !proposal_digest || *proposal_digest != binding.proposal_digest ||
      !MatchesOptionalDigest(*request, "approval_digest",
                             binding.approval_digest) ||
      !MatchesOptionalDigest(*request, "finalization_digest",
                             binding.finalization_digest) ||
      !base::StringToUint64(tokens[2], &generation) ||
      generation != binding.generation ||
      !base::StringToInt64(tokens[7], &issued) ||
      !base::StringToInt64(tokens[8], &expires) || issued < 0 ||
      issued > base::ClampAdd(now_ms, kClockSkewMs) || expires <= now_ms ||
      expires <= issued || expires - issued > kStatusLifetimeMs || !signature ||
      signature->size() != 64 || !base::ContainsOnlyChars(*signature, kHex)) {
    return false;
  }

  // The validated tokens and digests contain no JSON escape characters.
  // Field order and explicit nulls match AppMacosHostPairingStatusMaterial.
  const std::string material = base::StrCat(
      {R"(["magician.app-macos-host-pairing.status.v1",{"schema":")", kSchema,
       R"(","setup_id":")", binding.setup_id, R"(","generation":)",
       base::NumberToString(generation), R"(,"key_id":")", binding.key_id,
       R"(","proposal_digest":")", binding.proposal_digest,
       R"(","approval_digest":)", NullableDigest(binding.approval_digest),
       R"(,"finalization_digest":)",
       NullableDigest(binding.finalization_digest), R"(,"issued_at_ms":)",
       base::NumberToString(issued), R"(,"expires_at_ms":)",
       base::NumberToString(expires), "}]"});
  credential::Blake3Hasher mac(key);
  mac.Update(base::as_byte_span(material));
  const std::string expected = mac.FinalHex();
  return crypto::SecureMemEqual(base::as_byte_span(expected),
                                base::as_byte_span(*signature));
}

}  // namespace magican::apps_owner
