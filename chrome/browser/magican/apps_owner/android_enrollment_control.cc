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
      if (enrollment_id.empty() || enrollment_id.size() > 192 ||
          !std::ranges::all_of(enrollment_id, [](char ch) {
            return base::IsAsciiAlphaNumeric(ch) ||
                   std::string_view("_-.:/@#").contains(ch);
          })) {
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

}  // namespace magican::apps_owner
