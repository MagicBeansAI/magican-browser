// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_enrollment_control.h"

#include <algorithm>
#include <utility>

#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "chrome/browser/magican/apps_owner/desktop_identity.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"
#include "chrome/browser/magican/credential/credential_policy.h"

namespace magican::apps_owner {
namespace {

constexpr std::string_view kSchema = "magician.android-apps-owner.v1";

bool OwnerToken(std::string_view value) {
  return !value.empty() && value.size() <= 192 &&
         std::ranges::all_of(value, [](char ch) {
           return base::IsAsciiAlphaNumeric(ch) ||
                  std::string_view("_-.:/@#").contains(ch);
         });
}

std::optional<SignedAndroidEnrollmentRequest> SignRequest(
    std::string_view route,
    std::string_view operation,
    const std::optional<std::string>& body) {
  const auto owner = OwnerStore::OpenForBrowser();
  if (!owner) {
    return std::nullopt;
  }
  const auto key =
      DesktopIdentityKey::Load(*owner, /*trusted_settings_confirmation=*/false);
  if (!key) {
    return std::nullopt;
  }
  const auto& identity = key->metadata();
  const auto nonce = base::Uuid::GenerateRandomV4().AsLowercaseString();
  const auto now = base::Time::Now().InMillisecondsSinceUnixEpoch();
  const auto issued = base::NumberToString(now);
  const auto expires =
      base::NumberToString(now + base::Seconds(20).InMilliseconds());
  const auto digest =
      body ? base::StrCat({"\"blake3:",
                           credential::Blake3DocumentHex(base::StrCat(
                               {R"(["magician.android-apps-owner.native-body.v1",[")",
                                operation, "\",", *body, "]]"})),
                           "\""})
           : "null";
  const auto key_id = base::WriteJson(identity.key_id);
  const auto fingerprint = base::WriteJson(identity.fingerprint);
  if (!key_id || !fingerprint) {
    return std::nullopt;
  }
  const auto signing_bytes = base::StrCat(
      {R"(["magician.android-apps-owner.native-request.v1",")", kSchema,
       R"(",")", operation, R"(",")", nonce, "\",", digest, ",", issued,
       ",", expires, ",", *fingerprint, ",", *key_id, "]"});
  const auto signature = key->SignCanonical(signing_bytes);
  if (signature.empty()) {
    return std::nullopt;
  }
  auto envelope = base::StrCat(
      {R"({"authorization":{"schema":")", kSchema, R"(","operation":")",
       operation, R"(","request_nonce":")", nonce, R"(","body_digest":)",
       digest, R"(,"issued_at_ms":)", issued, R"(,"expires_at_ms":)", expires,
       R"(,"desktop_identity_digest":)", *fingerprint,
       R"(,"desktop_identity_key_id":)", *key_id,
       R"(,"desktop_identity_signature_hex":")", signature, "\"}"});
  if (body) {
    base::StrAppend(&envelope, {R"(,"body":)", *body});
  }
  envelope.push_back('}');
  // The Apps owner lock is released before the engine requests its own
  // independent high-water verification over the credential socket.
  return SignedAndroidEnrollmentRequest{route, std::move(envelope)};
}

}  // namespace

std::optional<SignedAndroidEnrollmentRequest> PrepareAndroidEnrollmentRequest(
    AndroidEnrollmentControl action,
    std::string_view trust_mode,
    std::string_view connection_mode,
    std::string_view enrollment_id) {
  switch (action) {
    case AndroidEnrollmentControl::kBegin:
      if ((trust_mode != "play_integrity" &&
           trust_mode != "owner_pinned_private_build") ||
          (connection_mode != "same_wifi" && connection_mode != "remote")) {
        return std::nullopt;
      }
      // The Rust DTO serializes trust_mode before connection_mode.
      return SignRequest("/native/enrollment/begin", "begin_enrollment",
                         base::StrCat({R"({"trust_mode":")", trust_mode,
                                       R"(","connection_mode":")",
                                       connection_mode, R"("})"}));
    case AndroidEnrollmentControl::kCancel:
      if (!OwnerToken(enrollment_id)) {
        return std::nullopt;
      }
      return SignRequest(
          "/native/enrollment/cancel", "cancel_enrollment",
          base::StrCat({R"({"enrollment_id":")", enrollment_id, R"("})"}));
    case AndroidEnrollmentControl::kListTargets:
      return SignRequest("/native/targets", "list_targets", std::nullopt);
  }
  return std::nullopt;
}

std::optional<SignedAndroidEnrollmentRequest> PrepareAndroidProposalRequest(
    const base::DictValue& args) {
  const auto* target = args.FindString("targetRef");
  const auto* generation = args.FindString("reviewGeneration");
  const auto* operation = args.FindString("operation");
  const auto* packages = args.FindList("allowedPackages");
  uint64_t expected = 0;
  if (!target || !target->starts_with("android-device:") ||
      !OwnerToken(*target) || !generation ||
      !base::StringToUint64(*generation, &expected) || !operation ||
      (*operation != "approve_actions" && *operation != "revoke_actions") ||
      !packages || packages->empty() || packages->size() > 128) {
    return std::nullopt;
  }
  std::string_view previous;
  for (const auto& entry : *packages) {
    if (!entry.is_string()) {
      return std::nullopt;
    }
    const auto& package = entry.GetString();
    if (package <= previous || package.size() > 255 ||
        !base::ContainsOnlyChars(package,
                                 "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRS"
                                 "TUVWXYZ0123456789._")) {
      return std::nullopt;
    }
    previous = package;
  }
  auto encoded = base::WriteJson(*packages);
  if (!encoded) {
    return std::nullopt;
  }
  return SignRequest(
      "/native/review/propose", "propose_review",
      base::StrCat({R"({"target_ref":")", *target,
                    R"(","expected_review_generation":)",
                    base::NumberToString(expected), R"(,"operation":")",
                    *operation, R"(","allowed_packages":)", *encoded, "}"}));
}

std::optional<SignedAndroidEnrollmentRequest> PrepareAndroidReceiptAdmission(
    std::string_view proposal_id,
    std::string_view proposal_digest) {
  if (!OwnerToken(proposal_id) || proposal_digest.size() != 71 ||
      !proposal_digest.starts_with("blake3:") ||
      !base::ContainsOnlyChars(proposal_digest.substr(7), "0123456789abcdef")) {
    return std::nullopt;
  }
  return SignRequest(
      "/native/receipt/prepare", "prepare_receipt",
      base::StrCat({R"({"proposal_id":")", proposal_id,
                    R"(","proposal_digest":")", proposal_digest, R"("})"}));
}

std::optional<SignedAndroidEnrollmentRequest> PrepareAndroidReceiptSubmission(
    std::string_view committed_receipt) {
  return SignRequest("/native/receipt", "submit_receipt",
                     std::string(committed_receipt));
}

std::optional<SignedAndroidEnrollmentRequest> PrepareAndroidPendingRequest() {
  return SignRequest("/native/pending", "list_pending", std::nullopt);
}

std::optional<SignedAndroidEnrollmentRequest>
PrepareAndroidRecoveryChallengeRequest() {
  return SignRequest("/native/recovery/challenge", "begin_recovery",
                     std::nullopt);
}

std::optional<SignedAndroidEnrollmentRequest> PrepareAndroidRecoverySubmission(
    std::string_view signed_snapshot) {
  return SignRequest("/native/recovery", "submit_recovery",
                     std::string(signed_snapshot));
}

}  // namespace magican::apps_owner
