// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_authority_document.h"

#include <algorithm>
#include <array>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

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
  std::string canonical;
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

using ReceiptTokens = std::array<std::string_view, kReceiptFieldCount>;

struct EncodedDecision {
  std::array<std::string, kReceiptFieldCount> fields;
  std::string proposal;
  std::string proposal_digest;
  uint64_t generation;
  uint64_t review_generation;
  int64_t issued_at_ms;
  int64_t expires_at_ms;
};

void AppendField(std::string& json,
                 const EncodedDecision& decision,
                 size_t index) {
  if (json.size() > 1) {
    json.push_back(',');
  }
  base::StrAppend(&json, {R"(")", base::span(kReceiptFields)[index], R"(":)",
                          base::span(decision.fields)[index]});
}

std::optional<EncodedDecision> EncodeDecision(
    const base::DictValue& document,
    const ReceiptTokens& tokens,
    const DesktopIdentityMetadata& identity,
    int64_t now_ms) {
  auto field = [&document](ReceiptField name) -> std::string_view {
    const auto* value = document.FindString(base::span(kReceiptFields)[name]);
    return value ? std::string_view(*value) : std::string_view();
  };
  auto token = [&tokens](ReceiptField name) -> std::string_view {
    return base::span(tokens)[name];
  };
  const auto* actions = document.FindList("actions");
  const auto* packages = document.FindList("allowed_packages");
  uint64_t generation = 0;
  uint64_t version = 0;
  uint64_t expected = 0;
  uint64_t resulting = 0;
  int64_t issued = 0;
  int64_t expires = 0;
  const bool no_previous =
      token(kPreviousDigest).empty() || token(kPreviousDigest) == "null";
  if (field(kSchema) != kReceiptSchema || !IsToken(field(kProposalId), 192) ||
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
      !base::StringToInt64(token(kExpires), &expires) || expires <= issued ||
      issued > base::ClampAdd(now_ms, kClockSkewMs) ||
      expires - issued > kMaxProposalLifetimeMs) {
    return std::nullopt;
  }

  // Encode every field once, in the legacy Rust struct order. The display
  // and proposal use the same subset, with the display digest appended only
  // to the proposal. The signed receipt starts with the proposal digest.
  EncodedDecision decision{.generation = generation,
                           .review_generation = resulting,
                           .issued_at_ms = issued,
                           .expires_at_ms = expires};
  auto& values = decision.fields;
  auto encoded = base::span(values);
  for (size_t index = 0; index < values.size(); ++index) {
    const auto* string = document.FindString(base::span(kReceiptFields)[index]);
    if (string) {
      encoded[index] = EncodeString(*string);
    }
  }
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
  std::string display = "{";
  AppendField(display, decision, kSchema);
  for (size_t index = kProposalId; index <= kPackages; ++index) {
    AppendField(display, decision, index);
  }
  AppendField(display, decision, kIssued);
  AppendField(display, decision, kExpires);
  if (DomainDigest("magician.android-apps-owner.display.v1", display + "}") !=
      field(kDisplayDigest)) {
    return std::nullopt;
  }
  AppendField(display, decision, kDisplayDigest);
  display.push_back('}');
  decision.proposal_digest =
      DomainDigest("magician.android-apps-owner.proposal.v1", display);
  decision.proposal = std::move(display);
  return decision;
}

std::optional<VerifiedReceipt> VerifyReceipt(
    std::string_view body,
    const DesktopIdentityMetadata& identity,
    const crypto::keypair::PublicKey& public_key,
    int64_t now_ms) {
  const auto document = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  ReceiptTokens tokens{};
  if (!document || !ReadClosedObjectTokens(body, kReceiptFields, tokens)) {
    return std::nullopt;
  }
  auto decision = EncodeDecision(*document, tokens, identity, now_ms);
  const auto* proposal_digest = document->FindString("proposal_digest");
  const auto* signature_hex =
      document->FindString("desktop_identity_signature_hex");
  const auto* key_id = document->FindString("desktop_identity_key_id");
  int64_t signed_at = 0;
  if (!decision || !proposal_digest ||
      decision->proposal_digest != *proposal_digest || !signature_hex ||
      !IsHex(*signature_hex, 128) || !key_id || *key_id != identity.key_id ||
      !base::StringToInt64(tokens[kSigned], &signed_at) ||
      signed_at < decision->issued_at_ms ||
      signed_at >= decision->expires_at_ms ||
      signed_at > base::ClampAdd(now_ms, kClockSkewMs)) {
    return std::nullopt;
  }
  decision->fields[kSigned] = base::NumberToString(signed_at);
  std::string receipt = "{";
  for (size_t index = 0; index < kSignature; ++index) {
    AppendField(receipt, *decision, index);
  }
  const auto signing =
      DomainTuple("magician.android-apps-owner.receipt.v1", receipt + "}");
  std::array<uint8_t, 64> signature{};
  if (!base::HexStringToSpan(*signature_hex, signature) ||
      !crypto::sign::Verify(crypto::sign::ED25519, public_key,
                            base::as_byte_span(signing), signature)) {
    return std::nullopt;
  }
  AppendField(receipt, *decision, kSignature);
  receipt.push_back('}');
  return VerifiedReceipt{
      decision->generation,
      {*document->FindString("principal"), *document->FindString("workspace"),
       *document->FindString("target_ref")},
      DomainDigest("magician.android-apps-owner.receipt-digest.v1", receipt),
      std::move(receipt)};
}

struct ParsedProposal {
  base::DictValue value;
  EncodedDecision decision;
};

std::optional<ParsedProposal> ParseLiveProposal(
    std::string_view json,
    const DesktopIdentityMetadata& identity,
    int64_t now_ms) {
  constexpr auto kProposalFields = [] {
    std::array<std::string_view, kSigned - 1> names{};
    names[0] = kReceiptFields[kSchema];
    for (size_t index = kProposalId; index < kSigned; ++index) {
      base::span(names)[index - 1] = base::span(kReceiptFields)[index];
    }
    return names;
  }();
  if (json.empty() || json.size() > 64 * 1024 || now_ms < 0) {
    return std::nullopt;
  }
  auto value = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  std::array<std::string_view, kProposalFields.size()> projected{};
  if (!value || !ReadClosedObjectTokens(json, kProposalFields, projected) ||
      std::ranges::any_of(projected, &std::string_view::empty)) {
    return std::nullopt;
  }
  ReceiptTokens tokens{};
  tokens[kSchema] = projected[0];
  for (size_t index = kProposalId; index < kSigned; ++index) {
    base::span(tokens)[index] = base::span(projected)[index - 1];
  }
  auto decision = EncodeDecision(*value, tokens, identity, now_ms);
  if (!decision || decision->issued_at_ms > now_ms ||
      decision->expires_at_ms <= now_ms) {
    return std::nullopt;
  }
  return ParsedProposal{std::move(*value), std::move(*decision)};
}

using Scope = std::tuple<std::string, std::string, std::string>;

Scope ReceiptScope(const base::DictValue& value) {
  return {*value.FindString("principal"), *value.FindString("workspace"),
          *value.FindString("target_ref")};
}

std::optional<std::vector<std::string_view>> AuthorityRecords(
    std::optional<std::string_view> document) {
  if (!document) {
    return std::vector<std::string_view>();
  }
  std::array<std::string_view, kDocumentFields.size()> tokens{};
  if (!ReadClosedObjectTokens(*document, kDocumentFields, tokens)) {
    return std::nullopt;
  }
  return ReadObjectArrayTokens(tokens[5], kMaxRecords);
}

bool CanReplaceRecord(const ParsedProposal& proposal,
                      std::string_view existing,
                      const base::DictValue& record) {
  const auto& next = proposal.value;
  const auto& old_operation = *record.FindString("operation");
  const auto& new_operation = *next.FindString("operation");
  if (old_operation == "revoke_device" ||
      new_operation == "enroll_attested_device") {
    return false;
  }
  constexpr auto kIdentityFields = std::to_array<std::string_view>(
      {"enrollment_id", "device_label", "key_id", "automation_identity_digest",
       "owner_app_package", "app_signing_sha256", "apk_sha256",
       "attestation_root_sha256", "attestation_security_level",
       "attestation_policy_digest"});
  for (const auto name : kIdentityFields) {
    if (*record.FindString(name) != *next.FindString(name)) {
      return false;
    }
  }
  ReceiptTokens raw{};
  uint64_t old_version = 0;
  uint64_t old_review = 0;
  if (!ReadClosedObjectTokens(existing, kReceiptFields, raw) ||
      !base::StringToUint64(raw[kAppVersion], &old_version) ||
      !base::StringToUint64(raw[kResultingGeneration], &old_review) ||
      base::NumberToString(old_version) !=
          proposal.decision.fields[kAppVersion] ||
      base::NumberToString(old_review) !=
          proposal.decision.fields[kExpectedGeneration]) {
    return false;
  }
  if (new_operation == "approve_actions") {
    return old_operation != "approve_actions";
  }
  return new_operation == "revoke_actions" &&
         old_operation == "approve_actions" &&
         *next.FindList("allowed_packages") ==
             *record.FindList("allowed_packages");
}

// Decide on the exact next transition against the verified records and retain
// every other record byte-for-byte. At most one record can share this scope.
bool ReplaceScope(std::vector<std::string_view>& records,
                  const ParsedProposal& proposal,
                  std::string_view receipt) {
  const Scope scope = ReceiptScope(proposal.value);
  const bool enrollment =
      *proposal.value.FindString("operation") == "enroll_attested_device";
  auto insertion = records.end();
  bool found = false;
  for (auto it = records.begin(); it != records.end(); ++it) {
    const auto record = base::JSONReader::ReadDict(*it, base::JSON_PARSE_RFC);
    if (!record) {
      return false;
    }
    const Scope current = ReceiptScope(*record);
    if (current == scope) {
      if (!CanReplaceRecord(proposal, *it, *record)) {
        return false;
      }
      *it = receipt;
      found = true;
    } else if (enrollment && std::get<0>(current) == std::get<0>(scope) &&
               std::get<1>(current) == std::get<1>(scope) &&
               (*record->FindString("enrollment_id") ==
                    *proposal.value.FindString("enrollment_id") ||
                *record->FindString("key_id") ==
                    *proposal.value.FindString("key_id"))) {
      return false;
    }
    if (insertion == records.end() && current > scope) {
      insertion = it;
    }
  }
  if (found) {
    return true;
  }
  if (!enrollment || records.size() >= kMaxRecords) {
    return false;
  }
  records.insert(insertion, receipt);
  return true;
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

std::optional<AndroidProposalReview> VerifyAndroidProposalForReview(
    std::string_view body,
    const DesktopIdentityMetadata& identity,
    int64_t now_ms) {
  auto proposal = ParseLiveProposal(body, identity, now_ms);
  if (!proposal) {
    return std::nullopt;
  }
  // Preserve reviewed u64 fields without rounding in WebUI.
  for (auto field :
       {kGeneration, kAppVersion, kExpectedGeneration, kResultingGeneration}) {
    proposal->value.Set(base::span(kReceiptFields)[field],
                        base::span(proposal->decision.fields)[field]);
  }
  return AndroidProposalReview{
      std::move(proposal->value), std::move(proposal->decision.proposal),
      std::move(proposal->decision.proposal_digest),
      proposal->decision.generation, proposal->decision.expires_at_ms};
}

std::optional<AndroidRecoveryReview> VerifyAndroidRecoveryForReview(
    std::string_view body,
    const DesktopIdentityMetadata& identity,
    int64_t now_ms) {
  constexpr auto kFields = std::to_array<std::string_view>(
      {"schema", "recovery_nonce", "desktop_identity_digest",
       "known_owner_generation", "known_latest_receipt_digest", "issued_at_ms",
       "expires_at_ms", "display_digest"});
  if (body.empty() || body.size() > 4096) {
    return std::nullopt;
  }
  auto parsed = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  std::array<std::string_view, kFields.size()> raw{};
  if (!parsed || !ReadClosedObjectTokens(body, kFields, raw)) {
    return std::nullopt;
  }
  const auto string = [&](std::string_view name) -> std::string_view {
    const auto* value = parsed->FindString(name);
    return value ? std::string_view(*value) : std::string_view();
  };
  uint64_t generation = 0;
  int64_t issued = 0;
  int64_t expires = 0;
  if (string("schema") != kReceiptSchema ||
      !IsToken(string("recovery_nonce"), 192) ||
      string("desktop_identity_digest") != identity.fingerprint ||
      !IsDigest(identity.fingerprint) ||
      !base::StringToUint64(raw[3], &generation) ||
      (generation == 0 ? raw[4] != "null"
                       : !IsDigest(string("known_latest_receipt_digest"))) ||
      !base::StringToInt64(raw[5], &issued) ||
      !base::StringToInt64(raw[6], &expires) || issued < 0 || issued > now_ms ||
      expires <= now_ms || expires - issued > kMaxProposalLifetimeMs) {
    return std::nullopt;
  }
  const std::string generation_json = base::NumberToString(generation);
  const std::string issued_json = base::NumberToString(issued);
  const std::string expires_json = base::NumberToString(expires);
  const std::string prior =
      generation == 0 ? "null"
                      : EncodeString(string("known_latest_receipt_digest"));
  const std::string nonce = EncodeString(string("recovery_nonce"));
  const std::string fingerprint = EncodeString(identity.fingerprint);
  const auto display = DomainDigest(
      "magician.android-apps-owner.recovery-display.v1",
      base::StrCat({"[", EncodeString(kReceiptSchema), ",", nonce, ",",
                    fingerprint, ",", generation_json, ",", prior, ",",
                    issued_json, ",", expires_json, "]"}));
  if (display != string("display_digest")) {
    return std::nullopt;
  }
  const auto challenge = DomainDigest(
      "magician.android-apps-owner.recovery-challenge.v1",
      base::StrCat(
          {R"({"schema":)", EncodeString(kReceiptSchema),
           R"(,"recovery_nonce":)", nonce, R"(,"desktop_identity_digest":)",
           fingerprint, R"(,"known_owner_generation":)", generation_json,
           R"(,"known_latest_receipt_digest":)", prior, R"(,"issued_at_ms":)",
           issued_json, R"(,"expires_at_ms":)", expires_json,
           R"(,"display_digest":)", EncodeString(display), "}"}));
  parsed->Set("known_owner_generation", generation_json);
  return AndroidRecoveryReview{std::move(*parsed), challenge};
}

std::optional<AndroidSignedRecovery> SignAndroidAuthorityRecovery(
    std::string_view challenge,
    std::string_view expected_display_digest,
    std::string_view document,
    const AndroidOwnerHighWater& head,
    const DesktopIdentityKey& identity,
    int64_t now_ms) {
  const auto review =
      VerifyAndroidRecoveryForReview(challenge, identity.metadata(), now_ms);
  const auto verified = VerifyAndroidAuthorityDocument(
      document, head.generation, identity.metadata(), now_ms);
  uint64_t known_generation = 0;
  const auto* latest =
      review ? review->display.FindString("known_latest_receipt_digest")
             : nullptr;
  if (!review || !verified || !head.latest_receipt_digest ||
      verified->latest_receipt_digest != head.latest_receipt_digest ||
      *review->display.FindString("display_digest") !=
          expected_display_digest ||
      !base::StringToUint64(
          *review->display.FindString("known_owner_generation"),
          &known_generation) ||
      known_generation > head.generation ||
      (known_generation == head.generation &&
       (!latest || *latest != *head.latest_receipt_digest))) {
    return std::nullopt;
  }
  const auto records = AuthorityRecords(document);
  std::array<uint8_t, 32> key_bytes{};
  if (!records || records->empty() ||
      !base::HexStringToSpan(identity.metadata().public_key_hex, key_bytes)) {
    return std::nullopt;
  }
  const auto public_key =
      crypto::keypair::PublicKey::FromEd25519PublicKey(key_bytes);
  auto snapshot = base::StrCat(
      {R"({"schema":)", EncodeString(kReceiptSchema), R"(,"challenge_digest":)",
       EncodeString(review->challenge_digest), R"(,"desktop_identity_digest":)",
       EncodeString(identity.metadata().fingerprint), R"(,"owner_generation":)",
       base::NumberToString(head.generation), R"(,"latest_receipt_digest":)",
       EncodeString(*head.latest_receipt_digest), R"(,"records":[)"});
  bool first = true;
  for (const auto record : *records) {
    const auto receipt =
        VerifyReceipt(record, identity.metadata(), public_key, now_ms);
    if (!receipt) {
      return std::nullopt;
    }
    if (!first) {
      snapshot.push_back(',');
    }
    first = false;
    base::StrAppend(&snapshot, {R"({"target_ref":)",
                                EncodeString(std::get<2>(receipt->scope)),
                                R"(,"receipt":)", receipt->canonical, "}"});
  }
  base::StrAppend(&snapshot,
                  {R"(],"signed_at_ms":)", base::NumberToString(now_ms),
                   R"(,"desktop_identity_key_id":)",
                   EncodeString(identity.metadata().key_id)});
  const auto signature = identity.SignCanonical(DomainTuple(
      "magician.android-apps-owner.recovery-snapshot.v1", snapshot + "}"));
  if (signature.empty()) {
    return std::nullopt;
  }
  base::StrAppend(&snapshot, {R"(,"desktop_identity_signature_hex":)",
                              EncodeString(signature), "}"});
  return AndroidSignedRecovery{
      snapshot,
      DomainDigest("magician.android-apps-owner.recovery-snapshot-digest.v1",
                   snapshot)};
}

std::optional<AndroidSignedDecision> SignAndroidOwnerDecision(
    std::string_view proposal_json,
    std::string_view expected_display_digest,
    std::optional<std::string_view> document,
    const AndroidOwnerHighWater& head,
    const DesktopIdentityKey& identity,
    int64_t now_ms) {
  auto proposal = ParseLiveProposal(proposal_json, identity.metadata(), now_ms);
  if (!proposal ||
      *proposal->value.FindString("display_digest") !=
          expected_display_digest ||
      head.generation == UINT64_MAX ||
      proposal->decision.generation != head.generation + 1) {
    return std::nullopt;
  }
  const auto* previous = proposal->value.FindString("previous_receipt_digest");
  if ((previous != nullptr) != head.latest_receipt_digest.has_value() ||
      (previous && *previous != *head.latest_receipt_digest)) {
    return std::nullopt;
  }
  if (document) {
    const auto recovered = VerifyAndroidAuthorityDocument(
        *document, head.generation, identity.metadata(), now_ms);
    if (!recovered ||
        recovered->latest_receipt_digest != head.latest_receipt_digest) {
      return std::nullopt;
    }
  } else if (head.generation != 0) {
    return std::nullopt;
  }

  auto& decision = proposal->decision;
  decision.fields[kProposalDigest] = EncodeString(decision.proposal_digest);
  decision.fields[kSigned] = base::NumberToString(now_ms);
  decision.fields[kDesktopKeyId] = EncodeString(identity.metadata().key_id);
  std::string receipt = "{";
  for (size_t index = 0; index < kSignature; ++index) {
    AppendField(receipt, decision, index);
  }
  // Check the transition itself before issuing its signature.
  auto records = AuthorityRecords(document);
  if (!records || !ReplaceScope(*records, *proposal, receipt)) {
    return std::nullopt;
  }
  const auto signature = identity.SignCanonical(
      DomainTuple("magician.android-apps-owner.receipt.v1", receipt + "}"));
  if (signature.empty()) {
    return std::nullopt;
  }
  decision.fields[kSignature] = EncodeString(signature);
  const std::string_view previous_receipt_view(receipt);
  // Replace the view of the unsigned receipt before its backing string grows.
  auto replacement = std::ranges::find(*records, previous_receipt_view);
  if (replacement == records->end()) {
    return std::nullopt;
  }
  const auto index = static_cast<size_t>(replacement - records->begin());
  AppendField(receipt, decision, kSignature);
  receipt.push_back('}');
  base::span(*records)[index] = receipt;
  const auto digest =
      DomainDigest("magician.android-apps-owner.receipt-digest.v1", receipt);
  auto next = base::StrCat(
      {R"({"schema":")", kStoreSchema, R"(","desktop_identity_digest":")",
       identity.metadata().fingerprint, R"(","owner_generation":)",
       base::NumberToString(decision.generation),
       R"(,"latest_receipt_digest":")", digest, R"(","latest_receipt":)",
       receipt, R"(,"records":[)"});
  for (size_t position = 0; position < records->size(); ++position) {
    if (position) {
      next.push_back(',');
    }
    next.append(base::span(*records)[position]);
  }
  base::StrAppend(&next, {"]}"});
  const auto verified = VerifyAndroidAuthorityDocument(
      next, decision.generation, identity.metadata(), now_ms);
  if (!verified || verified->latest_receipt_digest != digest) {
    return std::nullopt;
  }
  return AndroidSignedDecision{std::move(next),
                               std::move(receipt),
                               digest,
                               *proposal->value.FindString("target_ref"),
                               decision.generation,
                               decision.review_generation};
}

}  // namespace magican::apps_owner
