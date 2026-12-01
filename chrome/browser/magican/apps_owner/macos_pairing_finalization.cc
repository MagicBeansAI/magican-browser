// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_pairing_finalization.h"

#include <algorithm>
#include <array>
#include <utility>

#include "base/json/json_reader.h"
#include "base/numerics/clamped_math.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "chrome/browser/magican/apps_owner/closed_object_json.h"
#include "chrome/browser/magican/apps_owner/desktop_identity.h"
#include "chrome/browser/magican/apps_owner/macos_pairing_crypto.h"
#include "chrome/browser/magican/credential/credential_policy.h"

namespace magican::apps_owner {
namespace {

constexpr std::string_view kSchema = "magician.app-macos-host-pairing.v1";
constexpr std::string_view kHex = "0123456789abcdef";
constexpr size_t kMaxFinalizationBytes = 4096;
constexpr int64_t kClockSkewMs = 5000;
constexpr std::array<std::string_view, 11> kFields = {
    "schema",
    "setup_id",
    "generation",
    "key_id",
    "scope_binding_ref",
    "proposal_digest",
    "approval_digest",
    "owner_profile_digest",
    "owner_implementation_digest",
    "finalized_at_ms",
    "signature",
};

bool IsDigest(std::string_view value) {
  return value.starts_with("blake3:") && value.size() == 71 &&
         base::ContainsOnlyChars(value.substr(7), kHex);
}

bool IsToken(std::string_view value, size_t limit) {
  return !value.empty() && value.size() <= limit &&
         std::ranges::all_of(value, [](char ch) {
           return base::IsAsciiAlphaNumeric(ch) ||
                  std::string_view("_-.:/@#").find(ch) !=
                      std::string_view::npos;
         });
}

bool ValidBinding(const MacosApprovedPairing& binding) {
  return binding.generation > 0 && IsToken(binding.setup_id, 192) &&
         IsToken(binding.key_id, 64) &&
         IsToken(binding.scope_binding_ref, 192) &&
         IsDigest(binding.proposal_digest) &&
         IsDigest(binding.approval_digest) && binding.approved_at_ms >= 0 &&
         binding.expires_at_ms > binding.approved_at_ms;
}

bool ZeroKey(base::span<const uint8_t, 32> key) {
  return std::ranges::all_of(key, [](uint8_t byte) { return byte == 0; });
}

std::string PairingIdentityFields(const MacosApprovedPairing& binding) {
  return base::StrCat({R"({"schema":")", kSchema, R"(","setup_id":")",
                       binding.setup_id, R"(","generation":)",
                       base::NumberToString(binding.generation),
                       R"(,"key_id":")", binding.key_id, R"(")"});
}

}  // namespace

std::optional<VerifiedMacosPairingFinalization> VerifyMacosPairingFinalization(
    std::string_view body,
    const MacosApprovedPairing& binding,
    base::span<const uint8_t, 32> key,
    int64_t now_ms) {
  if (body.empty() || body.size() > kMaxFinalizationBytes || now_ms < 0 ||
      !ValidBinding(binding) || ZeroKey(key)) {
    return std::nullopt;
  }
  const auto request = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  std::array<std::string_view, kFields.size()> tokens{};
  if (!request || !ReadClosedObjectTokens(body, kFields, tokens)) {
    return std::nullopt;
  }
  const auto matches = [&request](std::string_view field,
                                  std::string_view value) {
    const auto* field_value = request->FindString(field);
    return field_value && *field_value == value;
  };
  const auto* profile = request->FindString("owner_profile_digest");
  const auto* implementation =
      request->FindString("owner_implementation_digest");
  const auto* signature = request->FindString("signature");
  uint64_t generation = 0;
  int64_t finalized = 0;
  if (!matches("schema", kSchema) || !matches("setup_id", binding.setup_id) ||
      !matches("key_id", binding.key_id) ||
      !matches("scope_binding_ref", binding.scope_binding_ref) ||
      !matches("proposal_digest", binding.proposal_digest) ||
      !matches("approval_digest", binding.approval_digest) ||
      !base::StringToUint64(tokens[2], &generation) ||
      generation != binding.generation ||
      !base::StringToInt64(tokens[9], &finalized) ||
      finalized < binding.approved_at_ms ||
      finalized >= binding.expires_at_ms ||
      finalized > base::ClampAdd(now_ms, kClockSkewMs) || !profile ||
      !IsDigest(*profile) || !implementation || !IsDigest(*implementation) ||
      !signature || signature->size() != 64 ||
      !base::ContainsOnlyChars(*signature, kHex)) {
    return std::nullopt;
  }

  std::string canonical = base::StrCat(
      {PairingIdentityFields(binding), R"(,"scope_binding_ref":")",
       binding.scope_binding_ref, R"(","proposal_digest":")",
       binding.proposal_digest, R"(","approval_digest":")",
       binding.approval_digest, R"(","owner_profile_digest":")", *profile,
       R"(","owner_implementation_digest":")", *implementation,
       R"(","finalized_at_ms":)", base::NumberToString(finalized), "}"});
  if (!VerifyMacosPairingMac("magician.app-macos-host-pairing.finalization.v1",
                             canonical, key, *signature)) {
    return std::nullopt;
  }
  canonical.pop_back();
  base::StrAppend(&canonical, {R"(,"signature":")", *signature, R"("})"});
  std::string digest =
      base::StrCat({"blake3:", credential::Blake3DocumentHex(canonical)});
  return VerifiedMacosPairingFinalization{std::move(canonical),
                                          std::move(digest), *profile,
                                          *implementation, finalized};
}

std::optional<std::string> SignMacosPairingFinalized(
    const VerifiedMacosPairingFinalization& finalization,
    const MacosApprovedPairing& binding,
    base::span<const uint8_t, 32> key,
    const DesktopIdentityKey& identity,
    int64_t now_ms) {
  // Re-bind the verified transition to the exact proposed key and approval
  // before issuing the activation receipt.
  const auto checked =
      VerifyMacosPairingFinalization(finalization.json, binding, key, now_ms);
  if (!checked || checked->digest != finalization.digest ||
      checked->finalized_at_ms > now_ms) {
    return std::nullopt;
  }
  const auto& identity_key_id = identity.metadata().key_id;
  if (!IsToken(identity_key_id, 96)) {
    return std::nullopt;
  }
  std::string material = base::StrCat(
      {PairingIdentityFields(binding), R"(,"finalization_digest":")",
       checked->digest, R"(","activated_at_ms":)", base::NumberToString(now_ms),
       "}"});
  const std::string mac = MacosPairingMac(
      "magician.app-macos-host-pairing.finalized.v1", material, key);
  const auto signed_bytes = base::StrCat(
      {R"(["magician.app-macos-desktop-identity.finalized.v1",)", material,
       R"(,")", mac, R"(",")", identity_key_id, R"("])"});
  const auto signature = identity.SignCanonical(signed_bytes);
  if (signature.empty()) {
    return std::nullopt;
  }
  material.pop_back();
  base::StrAppend(&material,
                  {R"(,"signature":")", mac, R"(","desktop_identity_key_id":")",
                   identity_key_id, R"(","desktop_identity_signature_hex":")",
                   signature, R"("})"});
  return material;
}

}  // namespace magican::apps_owner
