// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_authority_control.h"

#include <array>
#include <cstdint>
#include <optional>
#include <utility>

#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/synchronization/lock.h"
#include "base/time/time.h"
#include "chrome/browser/magican/apps_owner/android_authority_document.h"
#include "chrome/browser/magican/apps_owner/android_authority_store.h"
#include "chrome/browser/magican/apps_owner/android_bootstrap_state.h"
#include "chrome/browser/magican/apps_owner/closed_object_json.h"
#include "chrome/browser/magican/apps_owner/desktop_identity.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "crypto/keypair.h"
#include "crypto/sign.h"

namespace magican::apps_owner {
namespace {

constexpr char kDeliveryFile[] = "android-authority-delivery.json";
// The signed envelope wraps the payload as a JSON string twice.
constexpr size_t kDeliveryLimit =
    4 * credential::kMaxAndroidOwnerBodyBytes + 64 * 1024;
constexpr char kUnavailable[] =
    "The browser Android authority is unavailable or busy.";
constexpr char kWrongReview[] =
    "The Android review changed. Refresh and confirm the displayed review.";

struct Review {
  std::string origin;
  std::string body;
  base::DictValue display;
  bool recovery;
};

struct Delivery {
  Review review;
  std::string body;
  std::string generation;
  std::string latest_digest;
  std::string accepted_digest;
  std::string target;
  std::string review_generation;
};

struct Authority {
  DesktopIdentityKey key;
  AndroidAuthorityStore store;
  StateDirectory directory;
  std::optional<AndroidAuthorityDocument> document;
  AndroidOwnerHighWater head;
  bool bootstrap_pending;
};

base::Lock& ControlLock() {
  static base::NoDestructor<base::Lock> lock;
  return *lock;
}

// Accessed only while ControlLock is held. Unconfirmed material is discarded
// on restart. Declarations in a renderer cannot populate this slot.
std::optional<Review>& Pending() {
  static base::NoDestructor<std::optional<Review>> pending;
  return *pending;
}

int64_t NowMs() {
  return base::Time::Now().InMillisecondsSinceUnixEpoch();
}

base::DictValue Error(std::string_view text) {
  return base::DictValue().Set("ok", false).Set("error", text);
}

base::DictValue ShowReview(const Review& review, bool retry) {
  return base::DictValue()
      .Set("ok", true)
      .Set("available", true)
      .Set("recovery", review.recovery)
      .Set("retry", retry)
      .Set("review", review.display.Clone());
}

std::optional<Authority> OpenAuthority() {
  auto owner = OwnerStore::OpenForBrowser();
  if (!owner) {
    return std::nullopt;
  }
  auto key =
      DesktopIdentityKey::Load(*owner, /*trusted_settings_confirmation=*/false);
  if (!key) {
    return std::nullopt;
  }
  auto store = AndroidAuthorityStore::Open(*owner, key->metadata().fingerprint);
  auto directory = owner->coordination().Duplicate();
  if (!store || !directory) {
    return std::nullopt;
  }
  AndroidOwnerHighWater head{0, std::nullopt};
  const int64_t now = NowMs();
  auto document = store->Recover(
      [&](std::string_view bytes, uint64_t generation) {
        const auto verified = VerifyAndroidAuthorityDocument(
            bytes, generation, key->metadata(), now);
        if (!verified) {
          return false;
        }
        head = *verified;
        return true;
      },
      /*trusted_settings_confirmation=*/false);
  if (!document) {
    return std::nullopt;
  }
  const bool bootstrap_pending =
      HasPendingAndroidBootstrap(*owner, key->metadata(), head, now);
  return Authority{std::move(*key),       std::move(*store),
                   std::move(*directory), std::move(*document),
                   std::move(head),       bootstrap_pending};
}

std::string DeliverySigningBytes(std::string_view material) {
  return base::StrCat(
      {"magican.browser.android-authority-delivery.v1\n", material});
}

bool SaveDelivery(const Authority& authority, const Delivery& delivery) {
  const auto material =
      base::WriteJson(base::DictValue()
                          .Set("origin", delivery.review.origin)
                          .Set("display", delivery.review.display.Clone())
                          .Set("recovery", delivery.review.recovery)
                          .Set("body", delivery.body)
                          .Set("generation", delivery.generation)
                          .Set("latestDigest", delivery.latest_digest)
                          .Set("acceptedDigest", delivery.accepted_digest)
                          .Set("target", delivery.target)
                          .Set("reviewGeneration", delivery.review_generation));
  if (!material || material->size() > kDeliveryLimit) {
    return false;
  }
  const auto signature =
      authority.key.SignCanonical(DeliverySigningBytes(*material));
  if (signature.empty()) {
    return false;
  }
  const auto encoded = base::WriteJson(
      base::DictValue().Set("material", *material).Set("signature", signature));
  return encoded &&
         authority.directory.Replace(kDeliveryFile, *encoded, kDeliveryLimit)
             .has_value();
}

base::expected<std::optional<Delivery>, std::string> LoadDelivery(
    const Authority& authority) {
  const auto encoded = authority.directory.Read(kDeliveryFile, kDeliveryLimit);
  constexpr char kInvalid[] = "The signed Android delivery record is invalid.";
  if (!encoded) {
    return base::unexpected(std::string(kInvalid));
  }
  if (!*encoded || **encoded == "{}") {
    return std::nullopt;
  }
  const auto outer =
      base::JSONReader::ReadDict(**encoded, base::JSON_PARSE_RFC);
  const auto* material = outer ? outer->FindString("material") : nullptr;
  const auto* signature = outer ? outer->FindString("signature") : nullptr;
  std::array<uint8_t, 32> public_key{};
  std::array<uint8_t, 64> signature_bytes{};
  if (!material || !signature || outer->size() != 2) {
    return base::unexpected(std::string(kInvalid));
  }
  const auto signing_bytes = DeliverySigningBytes(*material);
  if (!base::HexStringToSpan(authority.key.metadata().public_key_hex,
                             public_key) ||
      !base::HexStringToSpan(*signature, signature_bytes) ||
      !crypto::sign::Verify(
          crypto::sign::ED25519,
          crypto::keypair::PublicKey::FromEd25519PublicKey(public_key),
          base::as_byte_span(signing_bytes), signature_bytes)) {
    return base::unexpected(std::string(kInvalid));
  }
  const auto parsed =
      base::JSONReader::ReadDict(*material, base::JSON_PARSE_RFC);
  if (!parsed || parsed->size() != 9) {
    return base::unexpected(std::string(kInvalid));
  }
  const auto* origin = parsed->FindString("origin");
  const auto* display = parsed->FindDict("display");
  const auto* body = parsed->FindString("body");
  const auto recovery = parsed->FindBool("recovery");
  const auto* generation = parsed->FindString("generation");
  const auto* latest = parsed->FindString("latestDigest");
  const auto* accepted = parsed->FindString("acceptedDigest");
  const auto* target = parsed->FindString("target");
  const auto* review_generation = parsed->FindString("reviewGeneration");
  uint64_t signed_generation = 0;
  if (!origin || !display || !body || !recovery || !generation || !latest ||
      !accepted || !target || !review_generation ||
      !base::StringToUint64(*generation, &signed_generation)) {
    return base::unexpected(std::string(kInvalid));
  }
  // The journal is written before a new decision commits. If the browser
  // exited before the anchor advanced, do not submit that signed decision.
  if (!*recovery && signed_generation > authority.head.generation &&
      signed_generation - authority.head.generation == 1) {
    return std::nullopt;
  }
  if (signed_generation != authority.head.generation ||
      !authority.head.latest_receipt_digest ||
      *authority.head.latest_receipt_digest != *latest) {
    return base::unexpected(std::string(kInvalid));
  }
  return std::optional(
      Delivery{Review{*origin, {}, display->Clone(), *recovery}, *body,
               *generation, *latest, *accepted, *target, *review_generation});
}

bool ClearMatchingDelivery(const Authority& authority,
                           const Delivery& delivery) {
  const auto current = LoadDelivery(authority);
  return current && *current &&
         (**current).review.origin == delivery.review.origin &&
         (**current).accepted_digest == delivery.accepted_digest &&
         authority.directory.Replace(kDeliveryFile, "{}", kDeliveryLimit)
             .has_value();
}

bool ExactAck(std::string_view body, const Delivery& delivery) {
  constexpr auto kFields = std::to_array<std::string_view>(
      {"owner_generation", "latest_receipt_digest", "accepted_receipt_digest",
       "target_ref", "review_generation"});
  std::array<std::string_view, kFields.size()> raw{};
  const auto parsed = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  if (!parsed || !ReadClosedObjectTokens(body, kFields, raw)) {
    return false;
  }
  const auto equals = [&](std::string_view key, std::string_view expected) {
    const auto* value = parsed->FindString(key);
    return value && *value == expected;
  };
  return raw[0] == delivery.generation &&
         equals("latest_receipt_digest", delivery.latest_digest) &&
         equals("accepted_receipt_digest", delivery.accepted_digest) &&
         (delivery.review.recovery ? raw[3] == "null" && raw[4] == "null"
                                   : equals("target_ref", delivery.target) &&
                                         raw[4] == delivery.review_generation);
}

base::expected<std::string, std::string> Request(
    std::optional<SignedAndroidEnrollmentRequest> request,
    SendAndroidOwnerRequest send) {
  if (!request ||
      request->body.size() > credential::kMaxAndroidOwnerBodyBytes) {
    return base::unexpected(
        std::string("The Android owner request could not be prepared."));
  }
  return send(std::move(*request));
}

base::DictValue SubmitDelivery(const Delivery& delivery,
                               SendAndroidOwnerRequest send) {
  const auto result = Request(
      delivery.review.recovery ? PrepareAndroidRecoverySubmission(delivery.body)
                               : PrepareAndroidReceiptSubmission(delivery.body),
      send);
  if (!result) {
    return Error(result.error());
  }
  if (!ExactAck(*result, delivery)) {
    return Error(
        "The engine did not acknowledge the exact signed Android review.");
  }
  const auto authority = OpenAuthority();
  if (!authority || !ClearMatchingDelivery(*authority, delivery)) {
    return Error(
        "The engine accepted the Android review. Refresh to finish local "
        "delivery.");
  }
  return base::DictValue().Set("ok", true);
}

bool MatchesConfirmation(const Review& review,
                         bool recovery,
                         const base::DictValue& args) {
  return review.recovery == recovery &&
         internal::MatchesAndroidReview(review.display, args, recovery);
}

base::expected<void, std::string> AdmitDecision(const base::DictValue& args,
                                                std::string_view origin,
                                                SendAndroidOwnerRequest send) {
  std::string digest;
  const auto* proposal_id = args.FindString("proposalId");
  {
    const auto authority = OpenAuthority();
    if (!authority || authority->bootstrap_pending) {
      return base::unexpected(std::string(kUnavailable));
    }
    const auto replay = LoadDelivery(*authority);
    if (!replay) {
      return base::unexpected(replay.error());
    }
    if (*replay) {
      if ((**replay).review.origin == origin &&
          MatchesConfirmation((**replay).review, false, args)) {
        return base::ok();
      }
      return base::unexpected(std::string(kWrongReview));
    }
    if (!proposal_id || !Pending() || Pending()->origin != origin ||
        !MatchesConfirmation(*Pending(), false, args)) {
      return base::unexpected(std::string(kWrongReview));
    }
    const auto verified = VerifyAndroidProposalForReview(
        Pending()->body, authority->key.metadata(), NowMs());
    if (!verified) {
      return base::unexpected(std::string(kWrongReview));
    }
    digest = verified->digest;
  }

  const auto result =
      Request(PrepareAndroidReceiptAdmission(*proposal_id, digest), send);
  if (!result) {
    return base::unexpected(result.error());
  }
  constexpr auto kFields =
      std::to_array<std::string_view>({"proposal_id", "proposal_digest"});
  std::array<std::string_view, kFields.size()> tokens{};
  const auto reply = base::JSONReader::ReadDict(*result, base::JSON_PARSE_RFC);
  if (!reply || !ReadClosedObjectTokens(*result, kFields, tokens) ||
      !reply->FindString("proposal_id") ||
      *reply->FindString("proposal_id") != *proposal_id ||
      !reply->FindString("proposal_digest") ||
      *reply->FindString("proposal_digest") != digest) {
    return base::unexpected(std::string(kWrongReview));
  }
  return base::ok();
}

base::expected<Delivery, std::string> PrepareDelivery(
    const base::DictValue& args,
    bool recovery,
    std::string_view origin,
    base::FunctionRef<bool()> scope_current) {
  const auto authority = OpenAuthority();
  if (!authority || !scope_current()) {
    return base::unexpected(std::string(kUnavailable));
  }
  if (authority->bootstrap_pending) {
    return base::unexpected(std::string(
        "Finish the Android owner identity approval before signing."));
  }
  auto replay = LoadDelivery(*authority);
  if (!replay) {
    return base::unexpected(replay.error());
  }
  if (*replay) {
    auto& retained = **replay;
    if (retained.review.origin != origin) {
      return base::unexpected(std::string(kWrongReview));
    }
    if (MatchesConfirmation(retained.review, recovery, args)) {
      return std::move(retained);
    }
    // A recovery must never replace an outstanding pairing mutation.
    // A new challenge can replace only an earlier recovery snapshot.
    if (!recovery || !retained.review.recovery) {
      return base::unexpected(std::string(kWrongReview));
    }
  }
  if (!Pending() || Pending()->origin != origin ||
      !MatchesConfirmation(*Pending(), recovery, args)) {
    return base::unexpected(std::string(kWrongReview));
  }

  const auto& review = *Pending();
  const int64_t now = NowMs();
  const auto& display_digest = *args.FindString("displayDigest");
  const std::optional<std::string_view> document =
      authority->document
          ? std::optional<std::string_view>(authority->document->json)
          : std::nullopt;
  Review display{review.origin, {}, review.display.Clone(), review.recovery};
  if (recovery) {
    const auto* generation =
        review.display.FindString("local_owner_generation");
    const auto* latest =
        review.display.FindString("local_latest_receipt_digest");
    if (!generation || !latest ||
        *generation != base::NumberToString(authority->head.generation) ||
        authority->head.latest_receipt_digest != *latest) {
      return base::unexpected(std::string(kWrongReview));
    }
    const auto signed_recovery =
        document ? SignAndroidAuthorityRecovery(review.body, display_digest,
                                                *document, authority->head,
                                                authority->key, now)
                 : std::nullopt;
    if (!signed_recovery || !authority->head.latest_receipt_digest) {
      return base::unexpected(std::string(kWrongReview));
    }
    Delivery delivery{std::move(display),
                      signed_recovery->snapshot,
                      base::NumberToString(authority->head.generation),
                      *authority->head.latest_receipt_digest,
                      signed_recovery->snapshot_digest,
                      {},
                      {}};
    if (!scope_current() || !SaveDelivery(*authority, delivery)) {
      return base::unexpected(std::string(kUnavailable));
    }
    return delivery;
  }

  const auto decision =
      SignAndroidOwnerDecision(review.body, display_digest, document,
                               authority->head, authority->key, now);
  if (!decision) {
    return base::unexpected(std::string(kWrongReview));
  }
  Delivery delivery{std::move(display),
                    decision->receipt,
                    base::NumberToString(decision->generation),
                    decision->receipt_digest,
                    decision->receipt_digest,
                    decision->target_ref,
                    base::NumberToString(decision->review_generation)};
  if (!scope_current() || !SaveDelivery(*authority, delivery) ||
      !scope_current() ||
      !authority->store.Commit(
          decision->document, decision->generation,
          [&](std::string_view bytes, uint64_t generation) {
            return VerifyAndroidAuthorityDocument(
                       bytes, generation, authority->key.metadata(), now)
                .has_value();
          },
          /*trusted_settings_confirmation=*/false)) {
    return base::unexpected(std::string(kUnavailable));
  }
  return delivery;
}

base::DictValue StageReview(std::string_view raw,
                            bool recovery,
                            std::string_view origin) {
  const auto authority = OpenAuthority();
  if (!authority) {
    return Error(kUnavailable);
  }
  if (recovery) {
    auto review =
        VerifyAndroidRecoveryForReview(raw, authority->key.metadata(), NowMs());
    if (!review || !authority->head.latest_receipt_digest) {
      return Error(
          "The Android recovery challenge or local authority is invalid.");
    }
    review->display.Set("local_owner_generation",
                        base::NumberToString(authority->head.generation));
    review->display.Set("local_latest_receipt_digest",
                        *authority->head.latest_receipt_digest);
    const auto replay = LoadDelivery(*authority);
    if (!replay) {
      return Error(replay.error());
    }
    if (*replay && (**replay).review.recovery &&
        (**replay).review.origin == origin &&
        (**replay).review.display == review->display) {
      return ShowReview((**replay).review, true);
    }
    Pending() = Review{std::string(origin), std::string(raw),
                       std::move(review->display), true};
  } else {
    auto review =
        VerifyAndroidProposalForReview(raw, authority->key.metadata(), NowMs());
    if (!review || review->generation <= authority->head.generation ||
        review->generation - authority->head.generation != 1) {
      return Error("The Android proposal does not match the local authority.");
    }
    const auto* previous =
        review->display.FindString("previous_receipt_digest");
    if (previous ? authority->head.latest_receipt_digest != *previous
                 : authority->head.latest_receipt_digest.has_value()) {
      return Error("The Android proposal does not match the local authority.");
    }
    Pending() = Review{std::string(origin), std::move(review->canonical_json),
                       std::move(review->display), false};
  }
  return ShowReview(*Pending(), false);
}

}  // namespace

namespace internal {

bool MatchesAndroidReview(const base::DictValue& display,
                          const base::DictValue& args,
                          bool recovery) {
  const auto equals = [&](std::string_view input, std::string_view displayed) {
    const auto* value = args.FindString(input);
    const auto* expected = display.FindString(displayed);
    return value && expected && *value == *expected;
  };
  return equals("displayDigest", "display_digest") &&
         (recovery
              ? equals("nonce", "recovery_nonce") &&
                    equals("localGeneration", "local_owner_generation") &&
                    equals("localReceiptDigest", "local_latest_receipt_digest")
              : equals("proposalId", "proposal_id") &&
                    equals("ownerGeneration", "owner_generation"));
}

base::DictValue CommitAdmittedAndroidDecision(
    base::expected<void, std::string> admission,
    base::FunctionRef<base::DictValue()> commit) {
  return admission ? commit() : Error(admission.error());
}

}  // namespace internal

base::DictValue RunAndroidAuthorityControl(
    AndroidAuthorityControl action,
    const base::DictValue& args,
    std::string_view engine_origin,
    base::FunctionRef<bool()> scope_current,
    SendAndroidOwnerRequest send) {
  base::AutoTryLock lock(ControlLock());
  if (!lock.is_acquired() || !scope_current()) {
    return Error(kUnavailable);
  }
  if (action == AndroidAuthorityControl::kConfirmProposal ||
      action == AndroidAuthorityControl::kConfirmRecovery) {
    const bool recovery = action == AndroidAuthorityControl::kConfirmRecovery;
    const auto commit = [&] {
      const auto delivery =
          PrepareDelivery(args, recovery, engine_origin, scope_current);
      if (!delivery) {
        return Error(delivery.error());
      }
      Pending().reset();
      return SubmitDelivery(*delivery, send);
    };
    if (recovery) {
      return commit();
    }
    return internal::CommitAdmittedAndroidDecision(
        AdmitDecision(args, engine_origin, send), commit);
  }
  {
    // Release the owner lease before the HTTP request. The engine verifies
    // the owner's high-water via the independent credential socket.
    const auto authority = OpenAuthority();
    if (!authority) {
      return Error(kUnavailable);
    }
    if (action == AndroidAuthorityControl::kBeginRecovery &&
        authority->bootstrap_pending) {
      return Error(
          "Finish the Android owner identity approval before starting "
          "recovery.");
    }
    const auto replay = LoadDelivery(*authority);
    if (!replay) {
      return Error(replay.error());
    }
    if (*replay) {
      const auto& retained = **replay;
      if (retained.review.origin != engine_origin) {
        return Error(kWrongReview);
      }
      if (action == AndroidAuthorityControl::kPending) {
        return ShowReview(retained.review, true);
      }
      if (action != AndroidAuthorityControl::kBeginRecovery ||
          !retained.review.recovery) {
        return Error(
            "Retry the signed Android decision before starting another "
            "review.");
      }
    }
  }
  if (Pending() && Pending()->origin == engine_origin) {
    const auto expires = Pending()->display.FindDouble("expires_at_ms");
    if (!expires || *expires <= static_cast<double>(NowMs())) {
      Pending().reset();
    } else if (Pending()->recovery &&
               action == AndroidAuthorityControl::kPending) {
      return ShowReview(*Pending(), false);
    } else if ((Pending()->recovery &&
                action == AndroidAuthorityControl::kPropose) ||
               (!Pending()->recovery &&
                action == AndroidAuthorityControl::kBeginRecovery)) {
      return Error(
          "Finish the displayed Android review before starting another.");
    }
  }
  if (action == AndroidAuthorityControl::kPropose) {
    const auto result = Request(PrepareAndroidProposalRequest(args), send);
    return result ? StageReview(*result, false, engine_origin)
                  : Error(result.error());
  }
  if (action == AndroidAuthorityControl::kBeginRecovery) {
    const auto result = Request(PrepareAndroidRecoveryChallengeRequest(), send);
    return result ? StageReview(*result, true, engine_origin)
                  : Error(result.error());
  }
  const auto result = Request(PrepareAndroidPendingRequest(), send);
  if (!result) {
    return Error(result.error());
  }
  constexpr std::array<std::string_view, 1> kFields = {"proposals"};
  std::array<std::string_view, kFields.size()> tokens{};
  if (!base::JSONReader::ReadDict(*result, base::JSON_PARSE_RFC) ||
      !ReadClosedObjectTokens(*result, kFields, tokens)) {
    return Error("The engine returned an invalid Android proposal list.");
  }
  const auto proposals = ReadObjectArrayTokens(tokens[0], 1);
  if (!proposals) {
    return Error("The engine returned competing Android proposals.");
  }
  if (proposals->empty()) {
    if (Pending() && Pending()->origin == engine_origin &&
        Pending()->recovery) {
      return ShowReview(*Pending(), false);
    }
    Pending().reset();
    return base::DictValue().Set("ok", true).Set("available", false);
  }
  return StageReview(proposals->front(), false, engine_origin);
}

base::DictValue RunAndroidEnrollmentCancellation(
    std::string_view engine_origin,
    std::string_view enrollment_id,
    base::FunctionRef<base::DictValue()> cancel) {
  base::AutoTryLock lock(ControlLock());
  if (!lock.is_acquired()) {
    return Error(kUnavailable);
  }
  if (Pending() && Pending()->origin == engine_origin && !Pending()->recovery) {
    const auto* displayed = Pending()->display.FindString("enrollment_id");
    if (displayed && *displayed == enrollment_id) {
      Pending().reset();
    }
  }
  return cancel();
}

}  // namespace magican::apps_owner
