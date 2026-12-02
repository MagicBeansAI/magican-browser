// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_authority_document.h"

#include <algorithm>
#include <array>
#include <string>
#include <tuple>

#include "base/json/json_reader.h"
#include "base/numerics/clamped_math.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "chrome/browser/magican/apps_owner/closed_object_json.h"
#include "chrome/browser/magican/apps_owner/desktop_identity.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "crypto/keypair.h"
#include "crypto/sign.h"

namespace magican::apps_owner {
namespace {

constexpr std::string_view kStoreSchema =
    "magician.desktop.android-owner-store.v1";
constexpr std::string_view kReceiptSchema = "magician.android-apps-owner.v1";
constexpr std::string_view kHex = "0123456789abcdef";
constexpr size_t kMaxRecords = 256;
constexpr size_t kMaxPackages = 128;
constexpr size_t kMaxDocumentBytes = 2 * 1024 * 1024;
constexpr int64_t kClockSkewMs = 5000;
constexpr int64_t kMaxProposalLifetimeMs = 120000;
constexpr std::array<std::string_view, 6> kDocumentFields = {
    "schema",           "desktop_identity_digest",
    "owner_generation", "latest_receipt_digest",
    "latest_receipt",   "records",
};
constexpr std::array<std::string_view, 8> kActions = {
    "snapshot", "screenshot", "launch", "close", "tap", "type", "key", "scroll",
};

enum ReceiptField {
  kSchema,
  kProposalDigest,
  kProposalId,
  kGeneration,
  kPreviousDigest,
  kDesktopDigest,
  kPrincipal,
  kWorkspace,
  kOperation,
  kEnrollment,
  kTarget,
  kLabel,
  kKeyId,
  kAutomationDigest,
  kOwnerPackage,
  kAppVersion,
  kAppSigning,
  kApk,
  kAttestationRoot,
  kSecurityLevel,
  kAttestationPolicy,
  kExpectedGeneration,
  kResultingGeneration,
  kRequestedActions,
  kPackages,
  kDisplayDigest,
  kIssued,
  kExpires,
  kSigned,
  kDesktopKeyId,
  kSignature,
  kReceiptFieldCount,
};

constexpr std::array<std::string_view, kReceiptFieldCount> kReceiptFields = {
    "schema",
    "proposal_digest",
    "proposal_id",
    "owner_generation",
    "previous_receipt_digest",
    "desktop_identity_digest",
    "principal",
    "workspace",
    "operation",
    "enrollment_id",
    "target_ref",
    "device_label",
    "key_id",
    "automation_identity_digest",
    "owner_app_package",
    "app_version_code",
    "app_signing_sha256",
    "apk_sha256",
    "attestation_root_sha256",
    "attestation_security_level",
    "attestation_policy_digest",
    "expected_review_generation",
    "resulting_review_generation",
    "actions",
    "allowed_packages",
    "display_digest",
    "issued_at_ms",
    "expires_at_ms",
    "signed_at_ms",
    "desktop_identity_key_id",
    "desktop_identity_signature_hex",
};

bool IsHex(std::string_view value, size_t size) {
  return value.size() == size && base::ContainsOnlyChars(value, kHex);
}

bool IsDigest(std::string_view value) {
  return value.starts_with("blake3:") && IsHex(value.substr(7), 64);
}

bool IsToken(std::string_view value, size_t limit) {
  return !value.empty() && value.size() <= limit &&
         std::ranges::all_of(value, [](char ch) {
           return base::IsAsciiAlphaNumeric(ch) ||
                  std::string_view("_-.:/@#").find(ch) !=
                      std::string_view::npos;
         });
}

bool IsDisplayText(std::string_view value, size_t limit) {
  if (value.empty() || value.size() > limit) {
    return false;
  }
  const auto utf16 = base::UTF8ToUTF16(value);
  return base::TrimWhitespace(utf16, base::TRIM_ALL) == utf16 &&
         std::ranges::none_of(utf16, [](char16_t ch) {
           return ch < 0x20 || (ch >= 0x7f && ch <= 0x9f);
         });
}

bool IsPackage(std::string_view value) {
  if (value.size() < 3 || value.size() > 255 ||
      value.find('.') == std::string_view::npos) {
    return false;
  }
  return std::ranges::all_of(
      base::SplitStringPiece(value, ".", base::KEEP_WHITESPACE,
                             base::SPLIT_WANT_ALL),
      [](std::string_view component) {
        return !component.empty() && base::IsAsciiAlpha(component.front()) &&
               std::ranges::all_of(component, [](char ch) {
                 return base::IsAsciiAlphaNumeric(ch) || ch == '_';
               });
      });
}

std::string EncodeString(std::string_view value) {
  // Receipt shape validation excludes controls. Serde escapes the two JSON
  // delimiters and copies the rest of this valid UTF-8 unchanged.
  std::string result = "\"";
  for (char ch : value) {
    if (ch == '"' || ch == '\\') {
      result.push_back('\\');
    }
    result.push_back(ch);
  }
  result.push_back('"');
  return result;
}

std::string EncodeList(const base::ListValue& list) {
  std::string json = "[";
  for (const auto& entry : list) {
    if (json.size() > 1) {
      json.push_back(',');
    }
    json.append(EncodeString(entry.GetString()));
  }
  json.push_back(']');
  return json;
}

std::string DomainTuple(std::string_view domain, std::string_view material) {
  return base::StrCat({R"([")", domain, R"(",)", material, "]"});
}

std::string DomainDigest(std::string_view domain, std::string_view material) {
  return base::StrCat({"blake3:", credential::Blake3DocumentHex(
                                      DomainTuple(domain, material))});
}

struct VerifiedReceipt {
  uint64_t generation;
  std::tuple<std::string, std::string, std::string> scope;
  std::string digest;
};

bool VerifyActionsAndPackages(const base::ListValue& actions,
                              const base::ListValue& packages,
                              std::string_view owner_package,
                              std::string_view operation,
                              uint64_t expected,
                              uint64_t resulting) {
  if (operation == "enroll_attested_device") {
    return expected == 0 && resulting == 0 && actions.empty() &&
           packages.empty();
  }
  if ((operation != "approve_actions" && operation != "revoke_actions") ||
      actions.size() != kActions.size() || packages.empty() ||
      packages.size() > kMaxPackages ||
      resulting != base::ClampAdd(expected, uint64_t{1})) {
    return false;
  }
  for (size_t index = 0; index < kActions.size(); ++index) {
    if (!actions[index].is_string() ||
        actions[index].GetString() != base::span(kActions)[index]) {
      return false;
    }
  }
  std::string_view previous;
  for (const auto& entry : packages) {
    if (!entry.is_string()) {
      return false;
    }
    const auto& package = entry.GetString();
    if (!IsPackage(package) || package <= previous ||
        package == owner_package || package == "ai.magicbeans.magican" ||
        package == "ai.magicbeans.magdroid") {
      return false;
    }
    previous = package;
  }
  return true;
}

std::optional<VerifiedReceipt> VerifyReceipt(
    std::string_view body,
    const DesktopIdentityMetadata& identity,
    const crypto::keypair::PublicKey& public_key,
    int64_t now_ms) {
  const auto document = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  std::array<std::string_view, kReceiptFieldCount> tokens{};
  if (!document || !ReadClosedObjectTokens(body, kReceiptFields, tokens)) {
    return std::nullopt;
  }
  auto field = [&document](ReceiptField name) -> std::string_view {
    const auto* value = document->FindString(base::span(kReceiptFields)[name]);
    return value ? std::string_view(*value) : std::string_view();
  };
  auto token = [&tokens](ReceiptField name) -> std::string_view {
    return base::span(tokens)[name];
  };
  const auto* actions = document->FindList("actions");
  const auto* packages = document->FindList("allowed_packages");
  uint64_t generation = 0;
  uint64_t version = 0;
  uint64_t expected = 0;
  uint64_t resulting = 0;
  int64_t issued = 0;
  int64_t expires = 0;
  int64_t signed_at = 0;
  const bool no_previous =
      token(kPreviousDigest).empty() || token(kPreviousDigest) == "null";
  if (field(kSchema) != kReceiptSchema || !IsDigest(field(kProposalDigest)) ||
      !IsToken(field(kProposalId), 192) ||
      !base::StringToUint64(token(kGeneration), &generation) ||
      generation == 0 || (generation == 1) != no_previous ||
      (!no_previous && !IsDigest(field(kPreviousDigest))) ||
      field(kDesktopDigest) != identity.fingerprint ||
      !IsDisplayText(field(kPrincipal), 192) ||
      !IsDisplayText(field(kWorkspace), 192) ||
      !IsToken(field(kEnrollment), 192) || !IsToken(field(kTarget), 192) ||
      !field(kTarget).starts_with("android-device:") ||
      !IsDisplayText(field(kLabel), 128) || !IsToken(field(kKeyId), 192) ||
      !IsDigest(field(kAutomationDigest)) || !IsPackage(field(kOwnerPackage)) ||
      !base::StringToUint64(token(kAppVersion), &version) || version == 0 ||
      !IsHex(field(kAppSigning), 64) || !IsHex(field(kApk), 64) ||
      !IsHex(field(kAttestationRoot), 64) ||
      (field(kSecurityLevel) != "tee" &&
       field(kSecurityLevel) != "strongbox") ||
      !IsDigest(field(kAttestationPolicy)) ||
      !base::StringToUint64(token(kExpectedGeneration), &expected) ||
      !base::StringToUint64(token(kResultingGeneration), &resulting) ||
      !actions || !packages ||
      !VerifyActionsAndPackages(*actions, *packages, field(kOwnerPackage),
                                field(kOperation), expected, resulting) ||
      !IsDigest(field(kDisplayDigest)) ||
      !base::StringToInt64(token(kIssued), &issued) || issued < 0 ||
      !base::StringToInt64(token(kExpires), &expires) ||
      !base::StringToInt64(token(kSigned), &signed_at) || expires <= issued ||
      signed_at < issued || signed_at >= expires ||
      signed_at > base::ClampAdd(now_ms, kClockSkewMs) ||
      expires - issued > kMaxProposalLifetimeMs ||
      field(kDesktopKeyId) != identity.key_id ||
      !IsHex(field(kSignature), 128)) {
    return std::nullopt;
  }

  // Encode every field once, in the legacy Rust struct order. The display
  // and proposal use the same subset, with the display digest appended only
  // to the proposal. The signed receipt starts with the proposal digest.
  std::array<std::string, kReceiptFieldCount> values;
  for (size_t index = 0; index < values.size(); ++index) {
    const auto* string =
        document->FindString(base::span(kReceiptFields)[index]);
    if (string) {
      base::span(values)[index] = EncodeString(*string);
    }
  }
  auto encoded = base::span(values);
  encoded[kPreviousDigest] =
      no_previous ? "null" : EncodeString(field(kPreviousDigest));
  encoded[kGeneration] = base::NumberToString(generation);
  encoded[kAppVersion] = base::NumberToString(version);
  encoded[kExpectedGeneration] = base::NumberToString(expected);
  encoded[kResultingGeneration] = base::NumberToString(resulting);
  encoded[kRequestedActions] = EncodeList(*actions);
  encoded[kPackages] = EncodeList(*packages);
  encoded[kIssued] = base::NumberToString(issued);
  encoded[kExpires] = base::NumberToString(expires);
  encoded[kSigned] = base::NumberToString(signed_at);

  const auto append = [&encoded](std::string& json, size_t index) {
    if (json.size() > 1) {
      json.push_back(',');
    }
    base::StrAppend(&json, {R"(")", base::span(kReceiptFields)[index], R"(":)",
                            encoded[index]});
  };
  std::string display = "{";
  append(display, kSchema);
  for (size_t index = kProposalId; index <= kPackages; ++index) {
    append(display, index);
  }
  append(display, kIssued);
  append(display, kExpires);
  if (DomainDigest("magician.android-apps-owner.display.v1", display + "}") !=
      field(kDisplayDigest)) {
    return std::nullopt;
  }
  append(display, kDisplayDigest);
  if (DomainDigest("magician.android-apps-owner.proposal.v1", display + "}") !=
      field(kProposalDigest)) {
    return std::nullopt;
  }

  std::string receipt = "{";
  for (size_t index = 0; index < kSignature; ++index) {
    append(receipt, index);
  }
  const auto signing =
      DomainTuple("magician.android-apps-owner.receipt.v1", receipt + "}");
  std::array<uint8_t, 64> signature{};
  if (!base::HexStringToSpan(field(kSignature), signature) ||
      !crypto::sign::Verify(crypto::sign::ED25519, public_key,
                            base::as_byte_span(signing), signature)) {
    return std::nullopt;
  }
  append(receipt, kSignature);
  receipt.push_back('}');
  return VerifiedReceipt{
      generation,
      {std::string(field(kPrincipal)), std::string(field(kWorkspace)),
       std::string(field(kTarget))},
      DomainDigest("magician.android-apps-owner.receipt-digest.v1", receipt)};
}

}  // namespace

std::optional<AndroidOwnerHighWater> VerifyAndroidAuthorityDocument(
    std::string_view body,
    uint64_t expected_generation,
    const DesktopIdentityMetadata& identity,
    int64_t now_ms) {
  if (body.empty() || body.size() > kMaxDocumentBytes || now_ms < 0 ||
      !IsToken(identity.key_id, 96) || !IsHex(identity.public_key_hex, 64) ||
      !IsDigest(identity.fingerprint) ||
      base::ContainsOnlyChars(identity.public_key_hex, "0") ||
      DomainDigest("magician.app-macos-desktop-identity.v1",
                   EncodeString(identity.key_id) + "," +
                       EncodeString(identity.public_key_hex)) !=
          identity.fingerprint) {
    return std::nullopt;
  }
  const auto document = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  std::array<std::string_view, kDocumentFields.size()> tokens{};
  if (!document || !ReadClosedObjectTokens(body, kDocumentFields, tokens)) {
    return std::nullopt;
  }
  const auto* schema = document->FindString("schema");
  const auto* desktop = document->FindString("desktop_identity_digest");
  const auto* latest_digest = document->FindString("latest_receipt_digest");
  uint64_t generation = 0;
  if (!schema || *schema != kStoreSchema || !desktop ||
      *desktop != identity.fingerprint ||
      !base::StringToUint64(tokens[2], &generation) ||
      generation != expected_generation) {
    return std::nullopt;
  }
  const auto records = ReadObjectArrayTokens(tokens[5], kMaxRecords);
  if (!records) {
    return std::nullopt;
  }
  if (generation == 0) {
    if ((!tokens[3].empty() && tokens[3] != "null") ||
        (!tokens[4].empty() && tokens[4] != "null") || !records->empty()) {
      return std::nullopt;
    }
    return AndroidOwnerHighWater{0, std::nullopt};
  }
  std::array<uint8_t, 32> raw_public_key{};
  if (!latest_digest || !IsDigest(*latest_digest) ||
      !base::HexStringToSpan(identity.public_key_hex, raw_public_key)) {
    return std::nullopt;
  }
  const auto public_key =
      crypto::keypair::PublicKey::FromEd25519PublicKey(raw_public_key);
  const auto latest = VerifyReceipt(tokens[4], identity, public_key, now_ms);
  if (!latest || latest->generation != generation ||
      latest->digest != *latest_digest) {
    return std::nullopt;
  }
  bool includes_latest = false;
  std::optional<decltype(latest->scope)> previous_scope;
  for (const auto raw : *records) {
    const auto record = VerifyReceipt(raw, identity, public_key, now_ms);
    if (!record || record->generation > generation ||
        (previous_scope && record->scope <= *previous_scope)) {
      return std::nullopt;
    }
    includes_latest |= record->digest == latest->digest;
    previous_scope = record->scope;
  }
  if (!includes_latest) {
    return std::nullopt;
  }
  return AndroidOwnerHighWater{generation, *latest_digest};
}

}  // namespace magican::apps_owner
