// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_bootstrap_state.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/json/json_reader.h"
#include "base/no_destructor.h"
#include "base/rand_util.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "base/thread_annotations.h"
#include "base/time/time.h"
#include "chrome/browser/magican/apps_owner/android_authority_document.h"
#include "chrome/browser/magican/apps_owner/android_authority_store.h"
#include "chrome/browser/magican/apps_owner/android_bootstrap_channel.h"
#include "chrome/browser/magican/apps_owner/android_bootstrap_format.h"
#include "chrome/browser/magican/apps_owner/closed_object_json.h"
#include "chrome/browser/magican/apps_owner/desktop_identity.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"
#include "chrome/browser/magican/credential/credential_policy.h"

namespace magican::apps_owner {
namespace {

constexpr std::string_view kBootstrapFile = "bootstrap.json";
constexpr std::string_view kStoreDirectory = "app-android-owner-v1";
constexpr std::string_view kReplaySchema =
    "magician.desktop.android-owner-bootstrap-replay.v1";
constexpr size_t kReplayLimit = 64 * 1024;
constexpr base::TimeDelta kFrameBudget = base::Seconds(20);

struct Approval {
  AndroidBootstrapRequest request;
  bool confirmed = false;
};

struct Ceremony {
  base::Lock lock;
  std::optional<AndroidBootstrapNonce> offer GUARDED_BY(lock);
  std::optional<AndroidBootstrapRebind> rebind GUARDED_BY(lock);
  std::optional<Approval> approval GUARDED_BY(lock);
};

Ceremony& State() {
  static base::NoDestructor<Ceremony> state;
  return *state;
}

base::DictValue Error(std::string_view message) {
  return base::DictValue().Set("ok", false).Set("error", message);
}

int64_t NowMs() {
  return base::Time::Now().InMillisecondsSinceUnixEpoch();
}

std::string Digest(std::string_view bytes) {
  return base::StrCat({"blake3:", credential::Blake3DocumentHex(bytes)});
}

template <size_t N>
std::optional<std::array<std::string_view, N>> ClosedFields(
    std::string_view json,
    const std::array<std::string_view, N>& names) {
  if (!base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC)) {
    return std::nullopt;
  }
  std::array<std::string_view, N> fields{};
  if (!ReadClosedObjectTokens(json, names, fields)) {
    return std::nullopt;
  }
  for (auto field : fields) {
    if (field.empty()) {
      return std::nullopt;
    }
  }
  return fields;
}

struct Replay {
  AndroidBootstrapRequest request;
  std::string completion_json;
  VerifiedAndroidBootstrapCompletion completion;
  std::string finalized_json;
  std::optional<AndroidBootstrapRebind> rebind;
};

base::expected<std::optional<Replay>, StoreError> LoadReplay(
    const StateDirectory& directory,
    const DesktopIdentityMetadata& identity,
    const AndroidOwnerHighWater& high_water,
    int64_t now) {
  const auto bytes = directory.Read(kBootstrapFile, kReplayLimit);
  if (!bytes.has_value()) {
    return base::unexpected(bytes.error());
  }
  if (!*bytes) {
    return std::nullopt;
  }
  constexpr auto kFields = std::to_array<std::string_view>(
      {"schema", "request", "desktop_identity_fingerprint", "completion",
       "finalized_status", "rebind_offer"});
  const auto fields = ClosedFields(**bytes, kFields);
  if (!fields || (*fields)[0] !=
                     R"("magician.desktop.android-owner-bootstrap-replay.v1")" ||
      (*fields)[2] != base::StrCat({R"(")", identity.fingerprint, R"(")"})) {
    return base::unexpected(StoreError::kInvalid);
  }
  const auto request =
      DecodeAndroidBootstrapRequest((*fields)[1], identity, now);
  auto completion = request ? VerifyAndroidBootstrapCompletion(
                                  *request, (*fields)[3], identity, now)
                            : std::nullopt;
  const bool finalized = (*fields)[4] != "null";
  if (!completion ||
      (finalized && !VerifyAndroidBootstrapFinalized(
                        (*fields)[4], *request, *completion, now))) {
    return base::unexpected(StoreError::kInvalid);
  }
  auto rebind = (*fields)[5] != "null"
                    ? VerifyAndroidBootstrapRebind(
                          (*fields)[5], request->bootstrap, identity, high_water,
                          finalized)
                    : std::nullopt;
  if (((*fields)[5] != "null" && !rebind) || !directory.Sync()) {
    return base::unexpected(StoreError::kInvalid);
  }
  return std::optional(
      Replay{*request, std::string((*fields)[3]), std::move(*completion),
             std::string((*fields)[4]), std::move(rebind)});
}

bool PersistReplay(const StateDirectory& directory,
                   const AndroidBootstrapRequest& request,
                   std::string_view completion,
                   std::string_view finalized,
                   const std::optional<AndroidBootstrapRebind>& rebind) {
  const auto json = base::StrCat(
      {R"({"schema":")", kReplaySchema, R"(","request":)", request.Encode(),
       R"(,"desktop_identity_fingerprint":")", request.fingerprint,
       R"(","completion":)", completion, R"(,"finalized_status":)", finalized,
       R"(,"rebind_offer":)", rebind ? rebind->json : "null", "}"});
  return directory.Replace(kBootstrapFile, json, kReplayLimit).has_value();
}

std::optional<std::string_view> Payload(std::string_view frame,
                                        std::string_view message,
                                        std::string_view name) {
  constexpr auto kMessage = std::to_array<std::string_view>({"message", "payload"});
  const auto outer = ClosedFields(frame, kMessage);
  if (!outer || (*outer)[0] != base::StrCat({R"(")", message, R"(")"})) {
    return std::nullopt;
  }
  const std::array<std::string_view, 2> names = {"schema", name};
  const auto payload = ClosedFields((*outer)[1], names);
  if (!payload ||
      (*payload)[0] != base::StrCat({R"(")", kAndroidBootstrapSocketSchema,
                                    R"(")"})) {
    return std::nullopt;
  }
  return (*payload)[1];
}

bool Send(int socket,
          std::string_view message,
          std::string_view key = {},
          std::string_view raw_value = {}) {
  auto frame = base::StrCat(
      {R"({"message":")", message, R"(","payload":{"schema":")",
       kAndroidBootstrapSocketSchema, R"(")"});
  if (!key.empty()) {
    base::StrAppend(&frame, {R"(,")", key, R"(":)", raw_value});
  }
  base::StrAppend(&frame, {"}}"});
  return WriteAndroidBootstrapFrame(socket, frame,
                                    base::TimeTicks::Now() + kFrameBudget);
}

bool Fresh(const AndroidBootstrapNonce& nonce, int64_t now) {
  return nonce.issued_at_ms <= now && now < nonce.expires_at_ms;
}

std::optional<AndroidOwnerHighWater> ReadAuthority(
    const OwnerStore& owner,
    const DesktopIdentityMetadata& identity,
    int64_t now) {
  const auto store = AndroidAuthorityStore::Open(owner, identity.fingerprint);
  if (!store) {
    return std::nullopt;
  }
  std::optional<AndroidOwnerHighWater> verified;
  const auto recovered = store->Recover(
      [&](std::string_view bytes, uint64_t generation) {
        verified = VerifyAndroidAuthorityDocument(bytes, generation, identity, now);
        return verified.has_value();
      },
      /*trusted_settings_confirmation=*/false);
  if (!recovered.has_value()) {
    return std::nullopt;
  }
  return *recovered ? verified
                    : std::optional(AndroidOwnerHighWater{0, std::nullopt});
}

enum class HelloResponse { kAwaiting, kRebind, kExpired, kChallenge, kCompletion };
struct HelloReply {
  HelloResponse response;
  std::string payload;
};

struct RecoveryCorrelation {
  std::string_view offer_digest;
  std::string_view fingerprint;
};

bool MatchRecovery(const AndroidBootstrapRebind& offer,
                   const DesktopIdentityMetadata& identity,
                   const RecoveryCorrelation& recovery) {
  return recovery.offer_digest == base::StrCat({R"(")", offer.digest, R"(")"}) &&
         recovery.fingerprint == base::StrCat({R"(")", identity.fingerprint, R"(")"});
}

HelloReply ExpireUnspent(const AndroidBootstrapNonce& nonce) {
  auto& state = State();
  base::AutoLock lock(state.lock);
  if (state.approval && state.approval->request.bootstrap == nonce) {
    state.approval.reset();
  }
  if (state.offer == nonce) {
    state.offer.reset();
    state.rebind.reset();
  }
  return HelloReply{HelloResponse::kExpired,
                    base::StrCat({R"(")", nonce.Digest(), R"(")"})};
}

bool QuotedDigest(std::string_view token) {
  return token.size() == 73 && token.starts_with(R"("blake3:)") &&
         token.ends_with('"') &&
         base::ContainsOnlyChars(token.substr(8, 64), "0123456789abcdef");
}

std::optional<HelloReply> HandleHello(
    const AndroidBootstrapNonce& nonce,
    const std::optional<RecoveryCorrelation>& recovery) {
  const auto owner = OwnerStore::OpenForBrowser();
  if (!owner) {
    return std::nullopt;
  }
  const auto directory = owner->app_data().OpenPrivateChild(kStoreDirectory, true);
  if (!directory) {
    return std::nullopt;
  }
  const auto now = NowMs();
  const auto identity = DesktopIdentityKey::Load(*owner, false);
  std::optional<AndroidBootstrapRebind> rebind;
  if (identity) {
    const auto& metadata = identity->metadata();
    const auto high_water = ReadAuthority(*owner, metadata, now);
    if (!high_water) {
      return std::nullopt;
    }
    const auto retained = LoadReplay(*directory, metadata, *high_water, now);
    if (!retained.has_value()) {
      return std::nullopt;
    }
    const bool spent = *retained && (**retained).request.bootstrap == nonce;
    if (spent) {
      const auto& replay = **retained;
      if (recovery && (!replay.rebind ||
                       !MatchRecovery(*replay.rebind, metadata, *recovery))) {
        return std::nullopt;
      }
      return HelloReply{HelloResponse::kCompletion, replay.completion_json};
    }
    // We have authenticated the runtime and verified durable replay. An
    // abandoned offer may now refer to an earlier authority head.
    if (CanExpireUnspentAndroidBootstrap(nonce, spent, now)) {
      if (recovery && recovery->fingerprint !=
                          base::StrCat({R"(")", metadata.fingerprint, R"(")"})) {
        return std::nullopt;
      }
      return ExpireUnspent(nonce);
    }
    std::optional<std::string> previous;
    if (*retained) {
      const auto& replay = **retained;
      previous = VerifyAndroidBootstrapFinalized(
          replay.finalized_json, replay.request, replay.completion, now);
      if (!previous) {
        return std::nullopt;
      }
    } else if (high_water->generation > 0) {
      previous = AndroidMissingBootstrapDigest(metadata, *high_water);
    }
    if (previous) {
      const auto pending_recovery = directory->Read("recovery.json", 2 * 1024 * 1024);
      if (!pending_recovery.has_value() || *pending_recovery) {
        return std::nullopt;
      }
      rebind = MakeAndroidBootstrapRebind(nonce, metadata, *previous, *high_water);
    }
    if (recovery && (!rebind || !MatchRecovery(*rebind, metadata, *recovery))) {
      return std::nullopt;
    }
  } else {
    const auto retained = directory->Read(kBootstrapFile, kReplayLimit);
    const auto authority = directory->Read("authority.json", 2 * 1024 * 1024);
    if (recovery || !retained.has_value() || *retained ||
        !authority.has_value() || *authority) {
      return std::nullopt;
    }
  }
  if (!Fresh(nonce, now)) {
    return CanExpireUnspentAndroidBootstrap(nonce, false, now)
               ? std::optional(ExpireUnspent(nonce))
               : std::nullopt;
  }
  auto& state = State();
  base::AutoLock lock(state.lock);
  if (state.offer && *state.offer != nonce && Fresh(*state.offer, now)) {
    return std::nullopt;
  }
  if (state.offer == nonce &&
      (state.rebind ? state.rebind->digest : std::string()) !=
          (rebind ? rebind->digest : std::string())) {
    // The durable head changed while an approval was displayed.
    state.offer.reset();
    state.rebind.reset();
    state.approval.reset();
    return std::nullopt;
  }
  if (state.offer != nonce) {
    state.approval.reset();
    state.offer = nonce;
    state.rebind = rebind;
  }
  if (state.approval && state.approval->request.bootstrap == nonce &&
      state.approval->confirmed && (!state.rebind || recovery)) {
    return HelloReply{HelloResponse::kChallenge,
                      state.approval->request.Encode()};
  }
  if (state.rebind) {
    return HelloReply{HelloResponse::kRebind, state.rebind->json};
  }
  return HelloReply{HelloResponse::kAwaiting,
                    base::StrCat({R"(")", nonce.Digest(), R"(")"})};
}

std::optional<std::string> SignCompletion(const AndroidBootstrapNonce& nonce,
                                           std::string_view challenge) {
  const auto owner = OwnerStore::OpenForBrowser();
  if (!owner) {
    return std::nullopt;
  }
  const auto directory = owner->app_data().OpenPrivateChild(kStoreDirectory);
  const auto identity = DesktopIdentityKey::Load(*owner, false);
  if (!directory || !identity) {
    return std::nullopt;
  }
  auto& state = State();
  base::AutoLock lock(state.lock);
  const auto now = NowMs();
  const auto high_water = ReadAuthority(*owner, identity->metadata(), now);
  if (!high_water) {
    return std::nullopt;
  }
  const auto replay = LoadReplay(*directory, identity->metadata(), *high_water, now);
  const bool identity_can_bind =
      state.rebind ? VerifyAndroidBootstrapRebind(
                         state.rebind->json, nonce, identity->metadata(), *high_water)
                         .has_value()
                   : replay.has_value() && !*replay &&
                         high_water->generation == 0;
  if (!replay.has_value() || !identity_can_bind || !state.approval ||
      !state.approval->confirmed || state.approval->request.bootstrap != nonce ||
      !Fresh(nonce, now)) {
    return std::nullopt;
  }
  const auto& request = state.approval->request;
  const auto expected = request.Challenge();
  if (challenge != expected || request.fingerprint != identity->metadata().fingerprint) {
    return std::nullopt;
  }
  const auto host = Digest(base::StrCat(
      {R"(["magician.android-apps-owner.browser-host.v1",")",
       identity->metadata().fingerprint, R"("])"}));
  const auto attestation = AttestDesktopIdentity(
      expected, {request.approval_digest, nonce.expires_at_ms},
      host, *identity, now);
  if (!attestation) {
    return std::nullopt;
  }
  const auto completion = base::StrCat(
      {R"({"challenge":)", attestation->challenge_json,
       R"(,"attestation":)", attestation->attestation_json, "}"});
  if (!VerifyAndroidBootstrapCompletion(
          request, completion, identity->metadata(), now) ||
      !PersistReplay(*directory, request, completion, "null", state.rebind)) {
    return std::nullopt;
  }
  state.approval.reset();
  state.offer.reset();
  state.rebind.reset();
  return completion;
}

std::optional<std::string> Finalize(std::string_view status) {
  const auto owner = OwnerStore::OpenForBrowser();
  if (!owner) {
    return std::nullopt;
  }
  const auto directory = owner->app_data().OpenPrivateChild(kStoreDirectory);
  const auto identity = DesktopIdentityKey::Load(*owner, false);
  if (!directory || !identity) {
    return std::nullopt;
  }
  const auto now = NowMs();
  const auto high_water = ReadAuthority(*owner, identity->metadata(), now);
  if (!high_water) {
    return std::nullopt;
  }
  const auto replay = LoadReplay(*directory, identity->metadata(), *high_water, now);
  if (!replay.has_value() || !*replay) {
    return std::nullopt;
  }
  const auto& record = **replay;
  const auto digest =
      VerifyAndroidBootstrapFinalized(status, record.request, record.completion,
                                      now);
  if (!digest ||
      (record.finalized_json != "null" && record.finalized_json != status)) {
    return std::nullopt;
  }
  if (record.finalized_json == "null" &&
      !PersistReplay(*directory, record.request, record.completion_json, status,
                     record.rebind)) {
    return std::nullopt;
  }
  return digest;
}

}  // namespace

void ServeAndroidBootstrap(int socket) {
  if (!VerifySignedMagicianSocketPeer(socket) || !OwnerStore::OpenForBrowser() ||
      !Send(socket, "peer_verified")) {
    return;
  }
  const auto first = ReadAndroidBootstrapFrame(
      socket, base::TimeTicks::Now() + kFrameBudget);
  if (!first) {
    return;
  }
  if (const auto finalized = Payload(*first, "finalized", "status")) {
    if (const auto digest = Finalize(*finalized)) {
      Send(socket, "finalized_ack", "status_digest",
           base::StrCat({R"(")", *digest, R"(")"}));
    }
    return;
  }
  auto bootstrap = Payload(*first, "hello", "bootstrap");
  std::optional<RecoveryCorrelation> recovery;
  if (const auto raw_recovery = Payload(*first, "recovery_hello", "recovery")) {
    constexpr auto kRecovery = std::to_array<std::string_view>(
        {"bootstrap", "rebind_offer_digest", "expected_desktop_identity_digest"});
    const auto fields = ClosedFields(*raw_recovery, kRecovery);
    if (!fields || !QuotedDigest((*fields)[1]) || !QuotedDigest((*fields)[2])) {
      return;
    }
    bootstrap = (*fields)[0];
    recovery = RecoveryCorrelation{(*fields)[1], (*fields)[2]};
  }
  const auto nonce = bootstrap ? DecodeAndroidBootstrapNonce(*bootstrap, NowMs())
                               : std::nullopt;
  const auto reply = nonce ? HandleHello(*nonce, recovery) : std::nullopt;
  if (!reply) {
    return;
  }
  if (reply->response == HelloResponse::kAwaiting) {
    Send(socket, "awaiting_native_approval", "bootstrap_digest", reply->payload);
    return;
  }
  if (reply->response == HelloResponse::kRebind) {
    Send(socket, "rebind_awaiting_native_approval", "offer", reply->payload);
    return;
  }
  if (reply->response == HelloResponse::kExpired) {
    Send(socket, "expired_unspent", "bootstrap_digest", reply->payload);
    return;
  }
  auto completion = reply->payload;
  if (reply->response == HelloResponse::kChallenge) {
    if (!Send(socket, "challenge_request", "request", reply->payload)) {
      return;
    }
    const auto frame = ReadAndroidBootstrapFrame(
        socket, base::TimeTicks::Now() + kFrameBudget);
    const auto challenge = frame ? Payload(*frame, "challenge", "challenge")
                                 : std::nullopt;
    auto signed_completion = challenge ? SignCompletion(*nonce, *challenge)
                                       : std::nullopt;
    if (!signed_completion) {
      return;
    }
    completion = std::move(*signed_completion);
  }
  if (!Send(socket, "completion", "completion", completion)) {
    return;
  }
  const auto frame = ReadAndroidBootstrapFrame(
      socket, base::TimeTicks::Now() + kFrameBudget);
  const auto status = frame ? Payload(*frame, "finalized", "status")
                            : std::nullopt;
  if (const auto digest = status ? Finalize(*status) : std::nullopt) {
    Send(socket, "finalized_ack", "status_digest",
         base::StrCat({R"(")", *digest, R"(")"}));
  }
}

bool HasPendingAndroidBootstrap(const OwnerStore& owner,
                                const DesktopIdentityMetadata& identity,
                                const AndroidOwnerHighWater& high_water,
                                int64_t now) {
  {
    auto& state = State();
    base::AutoLock lock(state.lock);
    if (state.offer && Fresh(*state.offer, now)) {
      return true;
    }
  }
  const auto directory = owner.app_data().OpenPrivateChild(kStoreDirectory);
  if (!directory) {
    return true;
  }
  const auto replay = LoadReplay(*directory, identity, high_water, now);
  // Signing changes the head a rebind is authorized against. Wait for its
  // durable finalization even after its in-memory approval has been consumed.
  return !replay.has_value() ||
         (*replay && (**replay).finalized_json == "null");
}

base::DictValue ReadAndroidBootstrapOffer() {
  const auto owner = OwnerStore::OpenForBrowser();
  if (!owner) {
    return Error("The browser Apps owner is unavailable or busy.");
  }
  auto& state = State();
  base::AutoLock lock(state.lock);
  if (!state.offer || !Fresh(*state.offer, NowMs())) {
    return base::DictValue().Set("ok", true).Set("available", false);
  }
  auto reply = base::DictValue()
                   .Set("ok", true)
                   .Set("available", true)
                   .Set("bootstrapNonce", state.offer->nonce)
                   .Set("expiresAtMs", static_cast<double>(state.offer->expires_at_ms));
  if (state.rebind) {
    reply.Set("rebindDisplayDigest", state.rebind->display_digest);
    reply.Set("rebindFingerprint", state.rebind->fingerprint);
    reply.Set("rebindGeneration", base::NumberToString(state.rebind->generation));
    if (state.rebind->latest_receipt_digest) {
      reply.Set("rebindReceiptDigest", *state.rebind->latest_receipt_digest);
    }
  }
  return reply;
}

base::DictValue BeginAndroidBootstrapApproval(const base::DictValue& args) {
  const auto* expected = args.FindString("bootstrapNonce");
  const auto owner = OwnerStore::OpenForBrowser();
  if (!owner) {
    return Error("The browser Apps owner is unavailable or busy.");
  }
  auto& state = State();
  base::AutoLock lock(state.lock);
  const auto* expected_rebind = args.FindString("rebindDisplayDigest");
  if (!expected || !state.offer || state.offer->nonce != *expected ||
      !Fresh(*state.offer, NowMs()) ||
      (state.rebind ? !expected_rebind || *expected_rebind != state.rebind->display_digest
                    : expected_rebind != nullptr) ||
      (state.approval && state.approval->confirmed)) {
    return Error("Magican has no matching Android identity challenge.");
  }
  const auto identity = DesktopIdentityKey::Load(*owner, !state.rebind);
  if (!identity) {
    return Error("The Android identity challenge could not be prepared.");
  }
  const auto& metadata = identity->metadata();
  const auto high_water = ReadAuthority(*owner, metadata, NowMs());
  if (!high_water || !Fresh(*state.offer, NowMs()) ||
      (state.rebind ? !VerifyAndroidBootstrapRebind(
                           state.rebind->json, *state.offer, metadata, *high_water)
                    : high_water->generation != 0)) {
    return Error("The Android owner authority changed before approval.");
  }
  auto code = base::HexEncodeLower(base::RandBytesAsVector(24));
  using namespace std::literals;
  state.approval = Approval{
      AndroidBootstrapRequest{*state.offer, metadata.key_id,
                               metadata.public_key_hex, metadata.fingerprint,
                               Digest(base::StrCat(
                                   {"magician.app-macos-desktop-owner-approval.v1\0"sv,
                                    code}))}};
  return base::DictValue()
      .Set("ok", true)
      .Set("bootstrapNonce", state.offer->nonce)
      .Set("desktopIdentityFingerprint", metadata.fingerprint)
      .Set("ownerApprovalCode", std::move(code))
      .Set("expiresAtMs", static_cast<double>(state.offer->expires_at_ms));
}

base::DictValue ConfirmAndroidBootstrapApproval(const base::DictValue& args) {
  const auto* nonce = args.FindString("bootstrapNonce");
  const auto* fingerprint = args.FindString("desktopIdentityFingerprint");
  const auto* rebind_digest = args.FindString("rebindDisplayDigest");
  const auto owner = OwnerStore::OpenForBrowser();
  if (!owner || !nonce || !fingerprint) {
    return Error("Review the exact Android owner identity first.");
  }
  auto& state = State();
  base::AutoLock lock(state.lock);
  if (!state.offer || !state.approval || !Fresh(*state.offer, NowMs()) ||
      state.approval->request.bootstrap != *state.offer ||
      *nonce != state.offer->nonce ||
      *fingerprint != state.approval->request.fingerprint ||
      (state.rebind ? !rebind_digest || *rebind_digest != state.rebind->display_digest
                    : rebind_digest != nullptr)) {
    return Error("The Android identity challenge has changed or expired.");
  }
  state.approval->confirmed = true;
  return base::DictValue().Set("ok", true);
}

}  // namespace magican::apps_owner
