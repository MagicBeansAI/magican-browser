// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_pairing_proposal.h"

#include <algorithm>
#include <array>
#include <limits>
#include <set>
#include <utility>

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
constexpr std::string_view kActionUrl =
    "http://127.0.0.1:3017/host/apps/macos/action";
constexpr size_t kMaxProposalBytes = 64 * 1024;
constexpr size_t kMaxTargets = 64;
constexpr int64_t kMaxLifetimeMs = 600000;
constexpr int64_t kClockSkewMs = 5000;
constexpr std::array<std::string_view, 15> kFields = {
    "schema",
    "setup_id",
    "generation",
    "previous_generation",
    "key_id",
    "signing_key_hex",
    "scope_binding_ref",
    "gateway_action_url",
    "gateway_endpoint_digest",
    "desktop_identity_attestation_digest",
    "requested_targets",
    "issued_at_ms",
    "expires_at_ms",
    "signature",
    "rotation_signature",
};
constexpr std::array<std::string_view, 2> kTargetFields = {
    "target_ref",
    "bundle_id",
};

bool IsToken(const std::string* value, size_t limit) {
  return value && !value->empty() && value->size() <= limit &&
         std::ranges::all_of(*value, [](char ch) {
           return base::IsAsciiAlphaNumeric(ch) ||
                  std::string_view("_-.:/@#").find(ch) !=
                      std::string_view::npos;
         });
}

bool IsHex(const std::string* value) {
  return value && value->size() == 64 && base::ContainsOnlyChars(*value, kHex);
}

bool IsDigest(std::string_view value) {
  return value.starts_with("blake3:") && value.size() == 71 &&
         base::ContainsOnlyChars(value.substr(7), kHex);
}

bool ProtectedBundleId(std::string_view lower) {
  constexpr std::array<std::string_view, 12> kProtected = {
      "com.apple.systempreferences", "com.apple.systemsettings",
      "com.apple.keychainaccess",    "com.apple.securityagent",
      "com.apple.terminal",          "com.googlecode.iterm2",
      "com.apple.scripteditor2",     "com.apple.automator",
      "com.apple.shortcuts",         "com.apple.activitymonitor",
      "com.1password.1password",     "com.agilebits.onepassword7",
  };
  return std::ranges::contains(kProtected, lower) ||
         lower.contains("passwordmanager") || lower.contains("authenticator");
}

bool IsAllowedBundleId(const std::string* value) {
  return value && value->size() <= 255 && !value->starts_with('.') &&
         !value->ends_with('.') && value->contains('.') &&
         !value->contains("..") &&
         std::ranges::all_of(*value,
                             [](char ch) {
                               return base::IsAsciiAlphaNumeric(ch) ||
                                      ch == '.' || ch == '-';
                             }) &&
         !ProtectedBundleId(base::ToLowerASCII(*value));
}

std::optional<std::string> CanonicalTargets(std::string_view body) {
  const auto elements = ReadObjectArrayTokens(body, kMaxTargets);
  if (!elements || elements->empty()) {
    return std::nullopt;
  }
  std::set<std::string> refs;
  std::set<std::string> bundles;
  std::string json = "[";
  for (const auto element : *elements) {
    const auto entry =
        base::JSONReader::ReadDict(element, base::JSON_PARSE_RFC);
    std::array<std::string_view, kTargetFields.size()> tokens{};
    if (!entry || !ReadClosedObjectTokens(element, kTargetFields, tokens)) {
      return std::nullopt;
    }
    const auto* ref = entry->FindString("target_ref");
    const auto* bundle = entry->FindString("bundle_id");
    if (!IsToken(ref, 192) || !IsAllowedBundleId(bundle) ||
        !refs.insert(*ref).second ||
        !bundles.insert(base::ToLowerASCII(*bundle)).second) {
      return std::nullopt;
    }
    if (json.size() > 1) {
      json.push_back(',');
    }
    base::StrAppend(&json, {R"({"target_ref":")", *ref, R"(","bundle_id":")",
                            *bundle, R"("})"});
  }
  json.push_back(']');
  return json;
}

bool MatchSignature(std::string_view domain,
                    std::string_view material,
                    base::span<const uint8_t, 32> key,
                    std::string_view signature) {
  credential::Blake3Hasher mac(key);
  const auto message = base::StrCat({R"([")", domain, R"(",)", material, "]"});
  mac.Update(base::as_byte_span(message));
  const std::string expected = mac.FinalHex();
  return crypto::SecureMemEqual(base::as_byte_span(expected),
                                base::as_byte_span(signature));
}

}  // namespace

std::optional<VerifiedMacosPairingProposal> VerifyMacosPairingProposal(
    std::string_view body,
    std::string_view attestation_digest,
    uint64_t generation_floor,
    std::optional<MacosPairingPredecessor> predecessor,
    int64_t now_ms) {
  if (body.empty() || body.size() > kMaxProposalBytes || now_ms < 0 ||
      !IsDigest(attestation_digest)) {
    return std::nullopt;
  }
  const auto request = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  std::array<std::string_view, kFields.size()> tokens{};
  if (!request || !ReadClosedObjectTokens(body, kFields, tokens)) {
    return std::nullopt;
  }

  const auto* schema = request->FindString("schema");
  const auto* setup_id = request->FindString("setup_id");
  const auto* key_id = request->FindString("key_id");
  const auto* key_hex = request->FindString("signing_key_hex");
  const auto* scope = request->FindString("scope_binding_ref");
  const auto* url = request->FindString("gateway_action_url");
  const auto* endpoint = request->FindString("gateway_endpoint_digest");
  const auto* attestation =
      request->FindString("desktop_identity_attestation_digest");
  const auto* signature = request->FindString("signature");
  uint64_t generation = 0;
  int64_t issued = 0;
  int64_t expires = 0;
  if (!schema || *schema != kSchema || !IsToken(setup_id, 192) ||
      !IsToken(key_id, 64) || !IsHex(key_hex) ||
      base::ContainsOnlyChars(*key_hex, "0") || !IsToken(scope, 192) || !url ||
      *url != kActionUrl || !endpoint || !IsDigest(*endpoint) || !attestation ||
      *attestation != attestation_digest || !IsHex(signature) ||
      !base::StringToUint64(tokens[2], &generation) ||
      generation <= generation_floor ||
      !base::StringToInt64(tokens[11], &issued) ||
      !base::StringToInt64(tokens[12], &expires) || issued < 0 ||
      issued > base::ClampAdd(now_ms, kClockSkewMs) || expires <= now_ms ||
      expires <= issued || expires - issued > kMaxLifetimeMs) {
    return std::nullopt;
  }
  const auto targets = CanonicalTargets(tokens[10]);
  if (!targets) {
    return std::nullopt;
  }

  const auto* rotation = request->FindString("rotation_signature");
  std::string previous = "null";
  if (predecessor) {
    uint64_t previous_generation = 0;
    if (!IsHex(rotation) || predecessor->generation == 0 ||
        predecessor->generation == std::numeric_limits<uint64_t>::max() ||
        !base::StringToUint64(tokens[3], &previous_generation) ||
        previous_generation != predecessor->generation ||
        generation != previous_generation + 1) {
      return std::nullopt;
    }
    previous = base::NumberToString(previous_generation);
  } else if ((!tokens[3].empty() && tokens[3] != "null") ||
             (!tokens[14].empty() && tokens[14] != "null")) {
    return std::nullopt;
  }

  const std::string prefix =
      base::StrCat({R"({"schema":")", kSchema, R"(","setup_id":")", *setup_id,
                    R"(","generation":)", base::NumberToString(generation),
                    R"(,"previous_generation":)", previous, R"(,"key_id":")",
                    *key_id, R"(")"});
  const std::string suffix = base::StrCat(
      {R"(,"scope_binding_ref":")", *scope, R"(","gateway_action_url":")",
       kActionUrl, R"(","gateway_endpoint_digest":")", *endpoint,
       R"(","desktop_identity_attestation_digest":")", attestation_digest,
       R"(","requested_targets":)", *targets, R"(,"issued_at_ms":)",
       base::NumberToString(issued), R"(,"expires_at_ms":)",
       base::NumberToString(expires)});
  const std::string material = base::StrCat(
      {prefix, R"(,"signing_key_digest":"blake3:)",
       credential::Blake3DocumentHex(*key_hex), R"(")", suffix, "}"});

  std::array<uint8_t, 32> key{};
  if (!base::HexStringToSpan(*key_hex, key)) {
    return std::nullopt;
  }
  const bool verified = MatchSignature(
      "magician.app-macos-host-pairing.proposal.v1", material, key, *signature);
  crypto::SecureZeroBuffer(key);
  if (!verified ||
      (predecessor &&
       !MatchSignature("magician.app-macos-host-pairing.rotation.v1", material,
                       predecessor->signing_key, *rotation))) {
    return std::nullopt;
  }
  const std::string rotation_json =
      rotation ? base::StrCat({R"(")", *rotation, R"(")"}) : "null";
  std::string canonical =
      base::StrCat({prefix, R"(,"signing_key_hex":")", *key_hex, R"(")", suffix,
                    R"(,"signature":")", *signature,
                    R"(","rotation_signature":)", rotation_json, "}"});
  std::string digest =
      base::StrCat({"blake3:", credential::Blake3DocumentHex(canonical)});
  return VerifiedMacosPairingProposal{std::move(canonical), std::move(digest),
                                      generation, expires};
}

}  // namespace magican::apps_owner
