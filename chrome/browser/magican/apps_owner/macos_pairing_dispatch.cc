// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_pairing_dispatch.h"

#include <algorithm>
#include <array>
#include <limits>
#include <string>
#include <utility>

#include "base/containers/span.h"
#include "base/functional/function_ref.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/no_destructor.h"
#include "base/rand_util.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "chrome/browser/magican/apps_owner/apps_owner_dispatcher.h"
#include "chrome/browser/magican/apps_owner/closed_object_json.h"
#include "chrome/browser/magican/apps_owner/cua_artifact.h"
#include "chrome/browser/magican/apps_owner/desktop_identity.h"
#include "chrome/browser/magican/apps_owner/macos_action_execute.h"
#include "chrome/browser/magican/apps_owner/macos_application_identity.h"
#include "chrome/browser/magican/apps_owner/macos_pairing_crypto.h"
#include "chrome/browser/magican/apps_owner/macos_pairing_finalization.h"
#include "chrome/browser/magican/apps_owner/macos_pairing_proposal.h"
#include "chrome/browser/magican/apps_owner/macos_pairing_status.h"
#include "chrome/browser/magican/apps_owner/macos_pairing_store.h"
#include "chrome/browser/magican/apps_owner/macos_private_io.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "crypto/keypair.h"
#include "crypto/sign.h"

namespace magican::apps_owner {
namespace {

using credential::AppsOwnerOperation;
using credential::AppsOwnerReply;

constexpr std::string_view kPairing = "magician.app-macos-host-pairing.v1";
constexpr std::string_view kDocument =
    "magician.desktop.app-macos-host-pairing.v3";
constexpr std::string_view kHex = "0123456789abcdef";

constexpr auto kRecordNames = std::to_array<std::string_view>(
    {"schema", "host_identity_digest", "generation_floor", "tcc_epoch_floor",
     "active", "pending", "revocation", "attested_bootstrap", "reset_anchor"});
constexpr auto kProposalNames = std::to_array<std::string_view>({
    "schema", "setup_id", "generation", "previous_generation", "key_id",
    "signing_key_hex", "scope_binding_ref", "gateway_action_url",
    "gateway_endpoint_digest", "desktop_identity_attestation_digest",
    "requested_targets", "issued_at_ms", "expires_at_ms", "signature",
    "rotation_signature",
});
constexpr auto kApprovalNames = std::to_array<std::string_view>({
    "schema", "setup_id", "generation", "key_id", "scope_binding_ref",
    "proposal_digest", "gateway_action_url", "gateway_endpoint_digest",
    "host_identity_digest", "cua_driver_binary_digest", "tcc_policy_digest",
    "tcc_epoch", "reviewed_targets", "approved_at_ms", "expires_at_ms",
    "signature", "desktop_identity_key_id", "desktop_identity_signature_hex",
});
constexpr auto kReceiptNames = std::to_array<std::string_view>({
    "schema", "setup_id", "generation", "key_id", "finalization_digest",
    "activated_at_ms", "signature", "desktop_identity_key_id",
    "desktop_identity_signature_hex",
});
constexpr auto kRevokedNames = std::to_array<std::string_view>({
    "schema", "setup_id", "generation", "key_id", "proposal_digest",
    "revoked_at_ms", "signature", "desktop_identity_key_id",
    "desktop_identity_signature_hex",
});

bool Absent(std::string_view json) {
  return json.empty() || json == "null";
}

bool DigestShape(std::string_view value) {
  return value.size() == 71 && value.starts_with("blake3:") &&
         base::ContainsOnlyChars(value.substr(7), kHex);
}

std::string Digest(std::string_view json) {
  return base::StrCat({"blake3:", credential::Blake3DocumentHex(json)});
}

std::string Quote(std::string_view value) {
  return base::StrCat({"\"", value, "\""});
}

AppsOwnerReply Refuse() {
  return {403, R"({"error":"Mac Apps pairing request refused"})"};
}

template <size_t N>
struct Fields {
  base::DictValue object;
  std::array<std::string_view, N> raw;

  std::string_view Text(std::string_view key) const {
    const auto* value = object.FindString(key);
    return value ? std::string_view(*value) : std::string_view();
  }

  std::optional<uint64_t> Uint(size_t i) const {
    uint64_t value;
    return base::StringToUint64(raw[i], &value)
               ? std::optional(value)
               : std::nullopt;
  }

  std::optional<int64_t> Time(size_t i) const {
    int64_t value;
    return base::StringToInt64(raw[i], &value) && value >= 0
               ? std::optional(value)
               : std::nullopt;
  }

  static std::optional<Fields> Parse(
      std::string_view json,
      const std::array<std::string_view, N>& names) {
    auto object = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
    std::array<std::string_view, N> raw{};
    if (!object || !ReadClosedObjectTokens(json, names, raw)) {
      return std::nullopt;
    }
    return Fields{std::move(*object), raw};
  }
};

std::string Serialize(base::span<const std::string_view> names,
                      base::span<const std::string_view> values) {
  std::string json = "{";
  for (size_t i = 0; i < names.size(); ++i) {
    if (i != 0) {
      json.push_back(',');
    }
    base::StrAppend(&json,
                    {"\"", names[i], "\":", values[i].empty() ? "null" : values[i]});
  }
  json.push_back('}');
  return json;
}

bool NativeSignature(const DesktopIdentityKey& identity,
                      std::string_view key_id,
                      std::string_view signature,
                      std::string_view material) {
  std::array<uint8_t, 32> key{};
  std::array<uint8_t, 64> bytes{};
  if (key_id != identity.metadata().key_id ||
      !base::HexStringToSpan(identity.metadata().public_key_hex, key) ||
      !base::HexStringToSpan(signature, bytes)) {
    return false;
  }
  return crypto::sign::Verify(
      crypto::sign::ED25519,
      crypto::keypair::PublicKey::FromEd25519PublicKey(key),
      base::as_byte_span(material), bytes);
}

struct Bootstrap {
  std::string_view challenge;
  std::string_view attestation;
  int64_t expires_at_ms;
};

std::optional<Bootstrap> VerifyBootstrap(std::string_view json,
                                         const DesktopIdentityKey& identity,
                                         std::string_view host_digest) {
  constexpr auto kNames =
      std::to_array<std::string_view>({"challenge", "attestation"});
  constexpr auto kChallenge = std::to_array<std::string_view>(
      {"schema", "desktop_identity_key_id", "desktop_identity_public_key_hex",
       "challenge_nonce", "owner_approval_code_digest", "issued_at_ms",
       "expires_at_ms"});
  constexpr auto kAttestation = std::to_array<std::string_view>(
      {"schema", "desktop_identity_key_id", "desktop_identity_public_key_hex",
       "challenge_digest", "host_identity_digest", "attested_at_ms",
       "signature_hex"});
  const auto fields = Fields<kNames.size()>::Parse(json, kNames);
  if (!fields) {
    return std::nullopt;
  }
  const auto challenge =
      Fields<kChallenge.size()>::Parse(fields->raw[0], kChallenge);
  const auto attestation =
      Fields<kAttestation.size()>::Parse(fields->raw[1], kAttestation);
  if (!challenge || !attestation) {
    return std::nullopt;
  }
  const auto signed_at = attestation->Time(5);
  const auto expiry = challenge->Time(6);
  if (!signed_at || !expiry) {
    return std::nullopt;
  }
  const auto material = internal::PrepareDesktopIdentityAttestation(
      fields->raw[0],
      {challenge->Text("owner_approval_code_digest"), *expiry}, host_digest,
      identity.metadata(), *signed_at);
  if (!material || material->challenge_json != fields->raw[0] ||
      Serialize(base::span(kAttestation).first<6>(),
                base::span(attestation->raw).first<6>()) != material->unsigned_json ||
      !NativeSignature(identity, attestation->Text("desktop_identity_key_id"),
                       attestation->Text("signature_hex"), material->signing_bytes)) {
    return std::nullopt;
  }
  return Bootstrap{fields->raw[0], fields->raw[1], *expiry};
}

struct Proposal {
  std::string_view json;
  std::string digest;
  std::string setup_id;
  std::string key_id;
  std::string scope;
  uint64_t generation;
  int64_t issued_at;
  int64_t expires_at;
  std::array<uint8_t, 32> key;
};

std::optional<Proposal> ReadProposal(std::string_view json,
                                     const Bootstrap& bootstrap) {
  const auto fields = Fields<kProposalNames.size()>::Parse(json, kProposalNames);
  if (!fields || std::ranges::any_of(fields->raw, &std::string_view::empty) ||
      fields->Text("schema") != kPairing ||
      fields->Text("gateway_action_url") !=
          "http://127.0.0.1:3017/host/apps/macos/action" ||
      fields->Text("desktop_identity_attestation_digest") !=
          Digest(bootstrap.attestation)) {
    return std::nullopt;
  }
  const auto generation = fields->Uint(2);
  const auto issued = fields->Time(11);
  const auto expires = fields->Time(12);
  std::array<uint8_t, 32> key{};
  if (!generation || *generation == 0 || !issued || !expires ||
      *expires <= *issued || *expires - *issued > 600000 ||
      !base::HexStringToSpan(fields->Text("signing_key_hex"), key) ||
      std::ranges::all_of(key, [](uint8_t byte) { return byte == 0; })) {
    return std::nullopt;
  }
  return Proposal{json, Digest(json), std::string(fields->Text("setup_id")),
                  std::string(fields->Text("key_id")),
                  std::string(fields->Text("scope_binding_ref")),
                  *generation, *issued, *expires, key};
}

struct Approval {
  std::string_view json;
  std::string digest;
  MacosActionAuthority authority;
  int64_t approved_at;
  int64_t expires_at;
};

std::optional<Approval> VerifyApproval(std::string_view json,
                                       std::string_view binary,
                                       const Proposal& proposal,
                                       const DesktopIdentityKey& identity,
                                       const MacosPairingFloor& floor) {
  const auto fields =
      Fields<kApprovalNames.size()>::Parse(json, kApprovalNames);
  const auto input =
      Fields<kProposalNames.size()>::Parse(proposal.json, kProposalNames);
  const auto path = base::JSONReader::Read(binary, base::JSON_PARSE_RFC);
  if (!fields || !input || !path || !path->is_string() ||
      !base::FilePath(path->GetString()).IsAbsolute() ||
      path->GetString().contains('\0') ||
      fields->Text("schema") != kPairing ||
      fields->Text("setup_id") != proposal.setup_id ||
      fields->Uint(2) != proposal.generation ||
      fields->Text("key_id") != proposal.key_id ||
      fields->Text("scope_binding_ref") != proposal.scope ||
      fields->Text("proposal_digest") != proposal.digest ||
      fields->Text("host_identity_digest") != floor.host_identity_digest ||
      fields->Text("gateway_action_url") != input->Text("gateway_action_url") ||
      fields->Text("gateway_endpoint_digest") != input->Text("gateway_endpoint_digest") ||
      !DigestShape(fields->Text("cua_driver_binary_digest")) ||
      !DigestShape(fields->Text("tcc_policy_digest"))) {
    return std::nullopt;
  }

  const auto epoch = fields->Uint(11);
  const auto approved = fields->Time(13);
  const auto expires = fields->Time(14);
  const auto requested = ReadObjectArrayTokens(input->raw[10], 64);
  const auto reviewed = ReadObjectArrayTokens(fields->raw[12], 64);
  if (!epoch || *epoch == 0 || *epoch > floor.tcc_epoch || !approved ||
      !expires || *approved < proposal.issued_at || *expires <= *approved ||
      *expires > proposal.expires_at || !requested || !reviewed ||
      requested->empty() || requested->size() != reviewed->size()) {
    return std::nullopt;
  }
  MacosActionAuthority authority{
      .key = proposal.key,
      .key_id = proposal.key_id,
      .host_identity_digest = floor.host_identity_digest,
      .cua_binary_digest = std::string(fields->Text("cua_driver_binary_digest")),
      .cua_binary = base::FilePath(path->GetString()),
      .tcc_policy_digest = std::string(fields->Text("tcc_policy_digest")),
      .tcc_epoch = *epoch,
  };
  constexpr auto kRequested = std::to_array<std::string_view>(
      {"target_ref", "bundle_id"});
  constexpr auto kReviewed = std::to_array<std::string_view>(
      {"target_ref", "bundle_id", "application_identity_digest"});
  for (size_t i = 0; i < requested->size(); ++i) {
    const auto expected = Fields<kRequested.size()>::Parse((*requested)[i], kRequested);
    const auto actual = Fields<kReviewed.size()>::Parse((*reviewed)[i], kReviewed);
    if (!expected || !actual ||
        expected->Text("target_ref") != actual->Text("target_ref") ||
        expected->Text("bundle_id") != actual->Text("bundle_id") ||
        actual->Text("bundle_id").empty() ||
        IsMacosProtectedApplication(actual->Text("bundle_id")) ||
        !DigestShape(actual->Text("application_identity_digest")) ||
        !authority.app_identities
             .try_emplace(std::string(actual->Text("bundle_id")),
                          actual->Text("application_identity_digest"))
             .second) {
      return std::nullopt;
    }
  }
  auto unsigned_json =
      Serialize(base::span(kApprovalNames).first<15>(),
                base::span(fields->raw).first<15>());
  unsigned_json.pop_back();
  base::StrAppend(&unsigned_json,
                  {R"(,"desktop_identity_key_id":)", fields->raw[16], "}"});
  const auto mac = fields->Text("signature");
  if (!VerifyMacosPairingMac("magician.app-macos-host-pairing.approval.v1",
                              unsigned_json, proposal.key, mac) ||
      !NativeSignature(
          identity, fields->Text("desktop_identity_key_id"),
          fields->Text("desktop_identity_signature_hex"),
          base::StrCat({R"(["magician.app-macos-desktop-identity.approval.v1",)",
                        unsigned_json, ",", fields->raw[15], "]"}))) {
    return std::nullopt;
  }
  return Approval{json, Digest(json), std::move(authority), *approved, *expires};
}

struct Entry {
  std::string_view bootstrap;
  Proposal proposal;
  std::string_view binary;
  std::optional<Approval> approval;
  std::optional<VerifiedMacosPairingFinalization> finalization;
  std::string_view receipt;
};

MacosApprovedPairing Binding(const Entry& entry) {
  return {entry.proposal.setup_id, entry.proposal.generation,
          entry.proposal.key_id, entry.proposal.scope, entry.proposal.digest,
          entry.approval->digest, entry.approval->approved_at,
          entry.approval->expires_at};
}

bool VerifyReceipt(std::string_view receipt,
                   const Entry& entry,
                   const DesktopIdentityKey& identity) {
  const auto fields = Fields<kReceiptNames.size()>::Parse(receipt, kReceiptNames);
  if (!fields || fields->Text("schema") != kPairing ||
      fields->Text("setup_id") != entry.proposal.setup_id ||
      fields->Uint(2) != entry.proposal.generation ||
      fields->Text("key_id") != entry.proposal.key_id ||
      fields->Text("finalization_digest") != entry.finalization->digest ||
      !fields->Time(5) || *fields->Time(5) < entry.finalization->finalized_at_ms) {
    return false;
  }
  const auto material = Serialize(base::span(kReceiptNames).first<6>(),
                                  base::span(fields->raw).first<6>());
  return VerifyMacosPairingMac("magician.app-macos-host-pairing.finalized.v1",
                              material, entry.proposal.key,
                              fields->Text("signature")) &&
         NativeSignature(
             identity, fields->Text("desktop_identity_key_id"),
             fields->Text("desktop_identity_signature_hex"),
             base::StrCat({R"(["magician.app-macos-desktop-identity.finalized.v1",)",
                           material, ",", fields->raw[6], ",", fields->raw[7], "]"}));
}

std::optional<Entry> VerifyEntry(std::string_view json,
                                 bool active,
                                 const DesktopIdentityKey& identity,
                                 const MacosPairingFloor& floor,
                                 const Entry* predecessor) {
  constexpr auto kPending = std::to_array<std::string_view>(
      {"bootstrap", "proposal", "approval", "cua_driver_binary"});
  constexpr auto kActive = std::to_array<std::string_view>(
      {"bootstrap", "proposal", "approval", "finalization", "finalized",
       "cua_driver_binary"});
  const auto pending_fields =
      active ? std::nullopt : Fields<kPending.size()>::Parse(json, kPending);
  const auto active_fields =
      active ? Fields<kActive.size()>::Parse(json, kActive) : std::nullopt;
  if (!pending_fields && !active_fields) {
    return std::nullopt;
  }
  const auto fields = active ? base::span<const std::string_view>(active_fields->raw)
                             : base::span<const std::string_view>(pending_fields->raw);
  const auto bootstrap =
      VerifyBootstrap(fields[0], identity, floor.host_identity_digest);
  auto proposal = bootstrap ? ReadProposal(fields[1], *bootstrap)
                            : std::nullopt;
  if (!proposal ||
      (active && proposal->generation != floor.generation) ||
      (!active && proposal->generation <= floor.generation)) {
    return std::nullopt;
  }
  // The historical active proposal is bound by the native approval signature
  // over its complete digest. Pending proposals must still prove rotation.
  std::optional<MacosPairingPredecessor> prior;
  if (predecessor) {
    prior.emplace(predecessor->proposal.generation, predecessor->proposal.key);
  }
  if (!active &&
      !VerifyMacosPairingProposal(fields[1], Digest(bootstrap->attestation),
                                  floor.generation, prior, proposal->issued_at)) {
    return std::nullopt;
  }
  Entry entry{.bootstrap = fields[0],
              .proposal = std::move(*proposal),
              .binary = fields.back()};
  if (Absent(fields[2]) && Absent(entry.binary) && !active) {
    return entry;
  }
  entry.approval = VerifyApproval(fields[2], entry.binary, entry.proposal,
                                  identity, floor);
  if (!entry.approval) {
    return std::nullopt;
  }
  if (!active) {
    return entry;
  }
  constexpr auto kFinal = std::to_array<std::string_view>({
      "schema", "setup_id", "generation", "key_id", "scope_binding_ref",
      "proposal_digest", "approval_digest", "owner_profile_digest",
      "owner_implementation_digest", "finalized_at_ms", "signature",
  });
  const auto finalize = Fields<kFinal.size()>::Parse(fields[3], kFinal);
  const auto finalized_at = finalize ? finalize->Time(9) : std::nullopt;
  if (!finalized_at) {
    return std::nullopt;
  }
  entry.finalization = VerifyMacosPairingFinalization(
      fields[3], Binding(entry), entry.proposal.key, *finalized_at);
  if (!entry.finalization || !VerifyReceipt(fields[4], entry, identity)) {
    return std::nullopt;
  }
  entry.approval->authority.owner_profile_digest =
      entry.finalization->owner_profile_digest;
  entry.approval->authority.owner_implementation_digest =
      entry.finalization->owner_implementation_digest;
  entry.receipt = fields[4];
  return entry;
}

bool VerifyRevoked(std::string_view json,
                    const DesktopIdentityKey& identity,
                    const MacosPairingFloor& floor) {
  const auto fields = Fields<kRevokedNames.size()>::Parse(json, kRevokedNames);
  const auto generation = fields ? fields->Uint(2) : std::nullopt;
  if (!fields || fields->Text("schema") != kPairing || !generation ||
      *generation == 0 || *generation >= floor.generation || !fields->Time(5) ||
      !DigestShape(fields->Text("proposal_digest"))) {
    return false;
  }
  return NativeSignature(
      identity, fields->Text("desktop_identity_key_id"),
      fields->Text("desktop_identity_signature_hex"),
      base::StrCat({R"(["magician.app-macos-desktop-identity.revoked.v1",)",
                    Serialize(base::span(kRevokedNames).first<6>(),
                              base::span(fields->raw).first<6>()),
                    ",", fields->raw[6], ",", fields->raw[7], "]"}));
}

bool VerifyResetAnchor(std::string_view json,
                        const DesktopIdentityKey& identity,
                        const MacosPairingFloor& floor) {
  constexpr auto kNames =
      std::to_array<std::string_view>({"challenge", "acknowledgment"});
  constexpr auto kChallenge = std::to_array<std::string_view>(
      {"schema", "scope_binding_ref", "reset_nonce", "issued_at_ms",
       "expires_at_ms"});
  constexpr auto kAck = std::to_array<std::string_view>(
      {"schema", "challenge_digest", "scope_binding_ref",
       "host_identity_digest", "desktop_identity_key_id",
       "desktop_identity_public_key_hex", "desktop_identity_digest",
       "prior_generation_floor", "approved_at_ms",
       "desktop_identity_signature_hex"});
  const auto fields = Fields<kNames.size()>::Parse(json, kNames);
  if (!fields) {
    return false;
  }
  const auto challenge = Fields<kChallenge.size()>::Parse(fields->raw[0], kChallenge);
  const auto ack = Fields<kAck.size()>::Parse(fields->raw[1], kAck);
  const auto prior_floor = ack ? ack->Uint(7) : std::nullopt;
  const auto issued = challenge ? challenge->Time(3) : std::nullopt;
  const auto expires = challenge ? challenge->Time(4) : std::nullopt;
  const auto approved = ack ? ack->Time(8) : std::nullopt;
  return challenge && ack && prior_floor && *prior_floor != 0 &&
         *prior_floor <= floor.generation && issued && expires && approved &&
         *issued <= *approved && *approved < *expires &&
         *expires - *issued <= 120000 && challenge->Text("schema") == kPairing &&
         ack->Text("schema") == kPairing &&
         ack->Text("scope_binding_ref") == challenge->Text("scope_binding_ref") &&
         ack->Text("challenge_digest") == Digest(fields->raw[0]) &&
         ack->Text("host_identity_digest") == floor.host_identity_digest &&
         ack->Text("desktop_identity_public_key_hex") == identity.metadata().public_key_hex &&
         ack->Text("desktop_identity_digest") == identity.metadata().fingerprint &&
         NativeSignature(
             identity, ack->Text("desktop_identity_key_id"),
             ack->Text("desktop_identity_signature_hex"),
             base::StrCat({R"(["magician.app-macos-desktop-identity.reset-ack.v1",)",
                           Serialize(base::span(kAck).first<9>(),
                                     base::span(ack->raw).first<9>()), "]"}));
}

struct Record {
  MacosPairingFloor floor;
  std::array<std::string_view, kRecordNames.size()> raw;
  std::optional<Entry> active;
  std::optional<Entry> pending;
  std::optional<Bootstrap> bootstrap;
};

std::optional<Record> VerifyRecord(std::string_view json,
                                    const DesktopIdentityKey& identity) {
  const auto fields = Fields<kRecordNames.size()>::Parse(json, kRecordNames);
  if (!fields || fields->Text("schema") != kDocument ||
      !DigestShape(fields->Text("host_identity_digest")) ||
      !fields->Uint(2) || !fields->Uint(3)) {
    return std::nullopt;
  }
  Record record{
      .floor = {std::string(fields->Text("host_identity_digest")),
                *fields->Uint(2), *fields->Uint(3)},
      .raw = fields->raw,
  };
  if (!Absent(record.raw[4])) {
    record.active =
        VerifyEntry(record.raw[4], true, identity, record.floor, nullptr);
    if (!record.active) {
      return std::nullopt;
    }
  }
  if (!Absent(record.raw[5])) {
    record.pending = VerifyEntry(record.raw[5], false, identity, record.floor,
                                 record.active ? &*record.active : nullptr);
    if (!record.pending) {
      return std::nullopt;
    }
  }
  if (!Absent(record.raw[6]) &&
      (record.active || record.pending ||
       !VerifyRevoked(record.raw[6], identity, record.floor))) {
    return std::nullopt;
  }
  if (!Absent(record.raw[7])) {
    record.bootstrap = VerifyBootstrap(record.raw[7], identity,
                                       record.floor.host_identity_digest);
    if (!record.bootstrap || record.pending) {
      return std::nullopt;
    }
  }
  if (!Absent(record.raw[8]) &&
      !VerifyResetAnchor(record.raw[8], identity, record.floor)) {
    return std::nullopt;
  }
  return record;
}

MacosPairingStatusBinding StatusBinding(const Entry& entry) {
  return {entry.proposal.setup_id,
          entry.proposal.generation,
          entry.proposal.key_id,
          entry.proposal.digest,
          entry.finalization ? std::optional<std::string_view>(entry.approval->digest)
                             : std::nullopt,
          entry.finalization ? std::optional<std::string_view>(entry.finalization->digest)
                             : std::nullopt};
}

AppsOwnerReply Status(std::string_view phase,
                      std::string_view member = {},
                      std::string_view value = {}) {
  return {200, member.empty()
                   ? base::StrCat({R"({"status":")", phase, R"("})"})
                   : base::StrCat({R"({"status":")", phase, R"(",")", member,
                                   R"(":)", value, "}"})};
}

bool MatchesRevoked(std::string_view body, std::string_view receipt) {
  const auto revoked = Fields<kRevokedNames.size()>::Parse(receipt, kRevokedNames);
  if (!revoked) {
    return false;
  }
  constexpr auto kStatusFields = std::to_array<std::string_view>(
      {"schema", "setup_id", "generation", "key_id", "proposal_digest",
       "approval_digest", "finalization_digest", "issued_at_ms",
       "expires_at_ms", "signature"});
  const auto status = Fields<kStatusFields.size()>::Parse(body, kStatusFields);
  return status && status->Text("schema") == kPairing &&
         status->Text("setup_id") == revoked->Text("setup_id") &&
         status->Uint(2) == revoked->Uint(2) &&
         status->Text("key_id") == revoked->Text("key_id") &&
         status->Text("proposal_digest") == revoked->Text("proposal_digest");
}

struct ApprovalCode {
  std::string digest;
  int64_t expires_at_ms;
};

struct NativeApprovalState {
  base::Lock lock;
  std::optional<ApprovalCode> pending GUARDED_BY(lock);
};

NativeApprovalState& NativeApproval() {
  static base::NoDestructor<NativeApprovalState> state;
  return *state;
}

base::DictValue SettingsFailure(std::string_view message) {
  return base::DictValue().Set("ok", false).Set("error", message);
}

std::optional<base::DictValue> ReviewMaterial(const Entry& entry) {
  constexpr auto kTargetNames = std::to_array<std::string_view>(
      {"target_ref", "bundle_id"});
  const auto proposal =
      Fields<kProposalNames.size()>::Parse(entry.proposal.json, kProposalNames);
  const auto targets =
      proposal ? ReadObjectArrayTokens(proposal->raw[10], 64) : std::nullopt;
  if (!targets || targets->empty()) {
    return std::nullopt;
  }
  base::ListValue requested;
  for (const auto target : *targets) {
    const auto row = Fields<kTargetNames.size()>::Parse(target, kTargetNames);
    if (!row || row->Text("target_ref").empty() || row->Text("bundle_id").empty()) {
      return std::nullopt;
    }
    requested.Append(base::DictValue()
                         .Set("targetRef", row->Text("target_ref"))
                         .Set("bundleId", row->Text("bundle_id")));
  }
  return base::DictValue()
      .Set("setupId", entry.proposal.setup_id)
      .Set("generation", base::NumberToString(entry.proposal.generation))
      .Set("scopeBindingRef", entry.proposal.scope)
      .Set("requestedTargets", std::move(requested));
}

std::optional<std::string> SignRevoked(const Entry& entry,
                                       const DesktopIdentityKey& identity,
                                       int64_t now_ms) {
  if (now_ms < entry.proposal.issued_at ||
      entry.proposal.generation == std::numeric_limits<uint64_t>::max()) {
    return std::nullopt;
  }
  std::string material = base::StrCat({
      R"({"schema":")", kPairing, R"(","setup_id":)", Quote(entry.proposal.setup_id),
      R"(,"generation":)", base::NumberToString(entry.proposal.generation),
      R"(,"key_id":)", Quote(entry.proposal.key_id),
      R"(,"proposal_digest":)", Quote(entry.proposal.digest),
      R"(,"revoked_at_ms":)", base::NumberToString(now_ms), "}"});
  const auto mac = MacosPairingMac(
      "magician.app-macos-host-pairing.revoked.v1", material, entry.proposal.key);
  const auto key = Quote(identity.metadata().key_id);
  const auto signature = identity.SignCanonical(
      base::StrCat({R"(["magician.app-macos-desktop-identity.revoked.v1",)",
                    material, ",", Quote(mac), ",", key, "]"}));
  if (signature.empty()) {
    return std::nullopt;
  }
  material.pop_back();
  base::StrAppend(&material, {R"(,"signature":)", Quote(mac),
                             R"(,"desktop_identity_key_id":)", key,
                             R"(,"desktop_identity_signature_hex":)",
                             Quote(signature), "}"});
  return material;
}

std::optional<MacosPairingFloor> VerifiedFloor(std::string_view json,
                                               const DesktopIdentityKey& key) {
  const auto record = VerifyRecord(json, key);
  return record ? std::optional(record->floor) : std::nullopt;
}

bool WriteRecord(const MacosPairingStore& store,
                 const std::optional<MacosPairingDocument>& previous,
                 const Record& record,
                 const DesktopIdentityKey& key) {
  return store.Replace(previous ? std::optional<std::string_view>(previous->digest)
                                : std::nullopt,
                       Serialize(kRecordNames, record.raw),
                       [&](std::string_view json) { return VerifiedFloor(json, key); })
      .has_value();
}

base::expected<OwnerStore, StoreError> OpenPairingOwner(bool wait_for_stop) {
  const auto deadline = base::TimeTicks::Now() + base::Seconds(10);
  while (true) {
    auto owner = OwnerStore::OpenForBrowser();
    if (owner || owner.error() != StoreError::kBusy || !wait_for_stop ||
        base::TimeTicks::Now() >= deadline) {
      return owner;
    }
    base::PlatformThread::Sleep(base::Milliseconds(50));
  }
}

base::DictValue RunNativePairing(
    base::FunctionRef<base::DictValue(
        const OwnerStore&,
        const DesktopIdentityKey&,
        const MacosPairingStore&,
        const std::optional<MacosPairingDocument>&,
        Record&)> action,
    bool revoking = false) {
  const auto owner = OpenPairingOwner(revoking);
  if (!owner) {
    return SettingsFailure(revoking
        ? "Actions are blocked. Retry revocation when the Mac owner settles."
        : "The browser Apps owner is unavailable or busy.");
  }
  if (!revoking && (BrowserMacosRevocationPending() ||
                    MacosRevocationPending(owner->coordination()))) {
    return SettingsFailure("Finish revoking Mac app access first.");
  }
  const auto identity = DesktopIdentityKey::Load(*owner, false);
  const auto store = MacosPairingStore::Open(*owner);
  if (!identity || !store) {
    return SettingsFailure("The Mac pairing identity is unavailable.");
  }
  const auto document = store->Load(
      [&](std::string_view json) { return VerifiedFloor(json, *identity); });
  auto record = document.has_value() && *document
                    ? VerifyRecord((**document).json, *identity)
                    : std::nullopt;
  if (!record) {
    return SettingsFailure("The Mac pairing record could not be verified.");
  }
  return action(*owner, *identity, *store, *document, *record);
}

}  // namespace

std::optional<MacosActionAuthority> ReadMacosActionAuthority(
    const OwnerStore& owner) {
  const auto identity = DesktopIdentityKey::Load(owner, false);
  const auto store = MacosPairingStore::Open(owner);
  if (!identity || !store) {
    return std::nullopt;
  }
  std::optional<MacosActionAuthority> authority;
  const auto document = store->Load([&](std::string_view json)
                                     -> std::optional<MacosPairingFloor> {
    auto record = VerifyRecord(json, *identity);
    if (!record) {
      return std::nullopt;
    }
    if (record->active) {
      authority = std::move(record->active->approval->authority);
    }
    return record->floor;
  });
  return document.has_value() ? std::move(authority) : std::nullopt;
}

credential::AppsOwnerReply DispatchMacosPairing(
    const OwnerStore& owner,
    credential::AppsOwnerOperation operation,
    std::string_view body,
    int64_t now_ms) {
  const auto identity = DesktopIdentityKey::Load(owner, false);
  const auto store = MacosPairingStore::Open(owner);
  if (!identity || !store || now_ms < 0) {
    return Refuse();
  }
  const auto verify = [&](std::string_view json)
      -> std::optional<MacosPairingFloor> {
    const auto record = VerifyRecord(json, *identity);
    return record ? std::optional(record->floor) : std::nullopt;
  };
  const auto document = store->Load(verify);
  if (!document.has_value() || !*document) {
    return Refuse();
  }
  auto record = VerifyRecord((**document).json, *identity);
  if (!record) {
    return Refuse();
  }
  const auto commit = [&] {
    return store->Replace((**document).digest,
                          Serialize(kRecordNames, record->raw), verify)
        .has_value();
  };

  if (operation == AppsOwnerOperation::kMacosPairingAttest) {
    if (record->bootstrap && record->bootstrap->challenge == body &&
        record->bootstrap->expires_at_ms > now_ms) {
      return {200, std::string(record->bootstrap->attestation)};
    }
    auto& native = NativeApproval();
    base::AutoLock guard(native.lock);
    if (!native.pending ||
        (record->pending && record->pending->proposal.expires_at > now_ms) ||
        (record->bootstrap && record->bootstrap->expires_at_ms > now_ms)) {
      return Refuse();
    }
    const auto attestation = AttestDesktopIdentity(
        body, {native.pending->digest, native.pending->expires_at_ms},
        record->floor.host_identity_digest, *identity, now_ms);
    if (!attestation) {
      return Refuse();
    }
    const auto bootstrap = base::StrCat({R"({"challenge":)",
                                        attestation->challenge_json,
                                        R"(,"attestation":)",
                                        attestation->attestation_json, "}"});
    record->raw[5] = "null";
    record->raw[7] = bootstrap;
    if (!commit()) {
      return Refuse();
    }
    native.pending.reset();
    return {200, attestation->attestation_json};
  }

  if (operation == AppsOwnerOperation::kMacosPairingPropose) {
    const auto reply = [](const Proposal& proposal) {
      return AppsOwnerReply{202, base::StrCat({
          R"({"schema":")", kPairing, R"(","status":"pending_native_approval",)",
          R"("setup_id":)", Quote(proposal.setup_id), R"(,"generation":)",
          base::NumberToString(proposal.generation), "}"})};
    };
    if (record->pending && record->pending->proposal.json == body &&
        record->pending->proposal.expires_at > now_ms) {
      return reply(record->pending->proposal);
    }
    if (!record->bootstrap || record->bootstrap->expires_at_ms <= now_ms ||
        (record->pending && record->pending->proposal.expires_at > now_ms)) {
      return Refuse();
    }
    std::optional<MacosPairingPredecessor> predecessor;
    if (record->active) {
      predecessor.emplace(record->active->proposal.generation,
                          record->active->proposal.key);
    }
    const auto verified = VerifyMacosPairingProposal(
        body, Digest(record->bootstrap->attestation), record->floor.generation,
        predecessor, now_ms);
    const auto proposal = verified ? ReadProposal(verified->json, *record->bootstrap)
                                   : std::nullopt;
    if (!proposal) {
      return Refuse();
    }
    const auto pending = base::StrCat(
        {R"({"bootstrap":)", record->raw[7], R"(,"proposal":)", verified->json,
         R"(,"approval":null,"cua_driver_binary":null})"});
    record->raw[5] = pending;
    record->raw[6] = "null";
    record->raw[7] = "null";
    return commit() ? reply(*proposal) : Refuse();
  }

  if (operation == AppsOwnerOperation::kMacosPairingFinalize) {
    if (!record->pending || !record->pending->approval) {
      return Refuse();
    }
    const auto& entry = *record->pending;
    const auto binding = Binding(entry);
    const auto finalization = VerifyMacosPairingFinalization(
        body, binding, entry.proposal.key, now_ms);
    const auto& authority = entry.approval->authority;
    if (!finalization || !VerifyCuaArtifact(owner, authority.cua_binary,
                                            authority.cua_binary_digest)) {
      return Refuse();
    }
    for (const auto& [bundle, expected] : authority.app_identities) {
      if (ReadMacosApplicationIdentity(bundle, std::nullopt) != expected) {
        return Refuse();
      }
    }
    const auto activated_at = base::Time::Now().InMillisecondsSinceUnixEpoch();
    const auto finalized = SignMacosPairingFinalized(
        *finalization, binding, entry.proposal.key, *identity, activated_at);
    if (!finalized) {
      return Refuse();
    }
    const auto generation = base::NumberToString(entry.proposal.generation);
    const auto active = base::StrCat({
        R"({"bootstrap":)", entry.bootstrap,
        R"(,"proposal":)", entry.proposal.json,
        R"(,"approval":)", entry.approval->json,
        R"(,"finalization":)", finalization->json,
        R"(,"finalized":)", *finalized,
        R"(,"cua_driver_binary":)", entry.binary, "}"});
    record->raw[2] = generation;
    record->raw[4] = active;
    record->raw[5] = "null";
    record->raw[6] = "null";
    return commit() ? AppsOwnerReply{200, *finalized} : Refuse();
  }

  const bool revoke = operation == AppsOwnerOperation::kMacosPairingRevoke;
  if (!revoke && operation != AppsOwnerOperation::kMacosPairingStatus) {
    return Refuse();
  }
  if (!Absent(record->raw[6]) && MatchesRevoked(body, record->raw[6])) {
    return Status("revoked", "revoked", record->raw[6]);
  }
  const Entry* entry = nullptr;
  if (record->pending &&
      VerifyMacosPairingStatus(body, StatusBinding(*record->pending),
                               record->pending->proposal.key, now_ms)) {
    entry = &*record->pending;
  } else if (record->active &&
             VerifyMacosPairingStatus(body, StatusBinding(*record->active),
                                      record->active->proposal.key, now_ms)) {
    entry = &*record->active;
  }
  if (!entry) {
    return Refuse();
  }
  if (!revoke) {
    if (entry->finalization) {
      return Status("active", "finalized", entry->receipt);
    }
    if (entry->proposal.expires_at <= now_ms) {
      return Refuse();
    }
    return entry->approval ? Status("approved", "approval", entry->approval->json)
                           : Status("pending");
  }
  // A rotation grants revoke authority only to the currently selected
  // proposal. The predecessor cannot revoke a newer pending generation.
  if (record->pending && entry != &*record->pending) {
    return Refuse();
  }
  const auto revoked = SignRevoked(*entry, *identity, now_ms);
  if (!revoked) {
    return Refuse();
  }
  const auto floor = base::NumberToString(entry->proposal.generation + 1);
  record->raw[2] = floor;
  record->raw[4] = "null";
  record->raw[5] = "null";
  record->raw[6] = *revoked;
  record->raw[7] = "null";
  return commit() ? Status("revoked", "revoked", *revoked) : Refuse();
}

base::DictValue ReadMacosPairingSettings() {
  const auto coordination = OpenDesktopCuaCoordination();
  const bool revoke_pending = BrowserMacosRevocationPending() ||
                              (coordination && MacosRevocationPending(*coordination));
  const int active_actions = BrowserMacosActiveActions();
  const auto refused = [&](std::string_view error) {
    return SettingsFailure(error)
        .Set("activeActions", active_actions)
        .Set("revokePending", revoke_pending);
  };
  const auto owner = OwnerStore::OpenForBrowser();
  if (!owner) {
    return refused("The browser Apps owner is unavailable or busy.");
  }
  const auto store = MacosPairingStore::Open(*owner);
  if (!store) {
    return refused("The Mac pairing store is unavailable.");
  }
  const auto identity = DesktopIdentityKey::Load(*owner, false);
  base::DictValue status;
  status.Set("ok", true);
  status.Set("paired", false);
  status.Set("activeActions", active_actions);
  status.Set("revokePending", revoke_pending);
  status.Set("ownerApprovalRequired", false);
  status.Set("generationFloor", "0");
  status.Set("resetEligible", false);
  status.Set("requestedTargets", base::ListValue());

  const auto doc = store->Load([&](std::string_view json)
                                -> std::optional<MacosPairingFloor> {
    const auto record = identity ? VerifyRecord(json, *identity) : std::nullopt;
    if (!record) {
      return std::nullopt;
    }
    status.Set("paired", record->active.has_value());
    status.Set("hostIdentityDigest", record->floor.host_identity_digest);
    status.Set("desktopIdentityDigest", identity->metadata().fingerprint);
    status.Set("generationFloor", base::NumberToString(record->floor.generation));
    const auto now = base::Time::Now().InMillisecondsSinceUnixEpoch();
    const bool pending = record->pending && record->pending->proposal.expires_at > now;
    status.Set("resetEligible",
               record->floor.generation > 0 && !record->active && !record->pending);
    if (pending) {
      auto review = ReviewMaterial(*record->pending);
      if (!review) {
        return std::nullopt;
      }
      status.Merge(std::move(*review));
      // Match exactly what the user can review. Do not expose the setup key.
      status.Set("reviewMaterialDigest", record->pending->proposal.digest);
      status.Set("expiresAtMs", static_cast<double>(record->pending->proposal.expires_at));
      status.Set("ownerApprovalRequired", !record->pending->approval);
    }
    return record->floor;
  });
  return doc.has_value()
             ? std::move(status)
             : refused("The Mac pairing record could not be verified.");
}

base::DictValue BeginMacosPairingIdentityApproval() {
  const auto owner = OwnerStore::OpenForBrowser();
  if (!owner) {
    return SettingsFailure("The browser Apps owner is unavailable or busy.");
  }
  if (BrowserMacosRevocationPending() ||
      MacosRevocationPending(owner->coordination())) {
    return SettingsFailure("Finish revoking Mac app access first.");
  }
  const auto identity = DesktopIdentityKey::Load(*owner, true);
  const auto store = MacosPairingStore::Open(*owner);
  if (!identity || !store) {
    return SettingsFailure("The Mac pairing identity is unavailable.");
  }
  const auto verify = [&](std::string_view json)
      -> std::optional<MacosPairingFloor> {
    const auto record = VerifyRecord(json, *identity);
    return record ? std::optional(record->floor) : std::nullopt;
  };
  const auto document = store->Load(verify);
  if (!document.has_value()) {
    return SettingsFailure("The Mac pairing record could not be verified.");
  }
  if (!*document) {
    const auto host = Quote(Digest(base::HexEncodeLower(base::RandBytesAsVector(32))));
    const auto schema = Quote(kDocument);
    const std::array<std::string_view, kRecordNames.size()> initial = {
        schema, host, "0", "0", "null", "null", "null", "null", "null"};
    if (!store->Replace(std::nullopt, Serialize(kRecordNames, initial), verify,
                        /*trusted_settings_initialization=*/true)) {
      return SettingsFailure("The Mac pairing record could not be initialized.");
    }
  }
  const auto now = base::Time::Now().InMillisecondsSinceUnixEpoch();
  auto code = base::HexEncodeLower(base::RandBytesAsVector(24));
  using namespace std::literals;
  const auto digest = Digest(
      base::StrCat({"magician.app-macos-desktop-owner-approval.v1\0"sv, code}));
  const int64_t expires = now + base::Minutes(5).InMilliseconds();
  auto& native = NativeApproval();
  {
    base::AutoLock guard(native.lock);
    native.pending = ApprovalCode{digest, expires};
  }
  const auto& meta = identity->metadata();
  return base::DictValue()
      .Set("ok", true)
      .Set("desktop_identity_key_id", meta.key_id)
      .Set("desktop_identity_public_key_hex", meta.public_key_hex)
      .Set("desktop_identity_fingerprint", meta.fingerprint)
      .Set("owner_approval_code", std::move(code))
      .Set("expires_at_ms", static_cast<double>(expires));
}

base::DictValue ApproveMacosPairingSettings(const base::DictValue& args) {
  const auto* setup = args.FindString("setupId");
  const auto* generation = args.FindString("expectedGeneration");
  const auto* reviewed = args.FindString("expectedReviewMaterialDigest");
  const auto* binary = args.FindString("cuaDriverBinary");
  if (args.size() != 4u || !setup || !generation || !reviewed || !binary ||
      binary->size() > 1024) {
    return SettingsFailure("Review the exact Mac pairing proposal first.");
  }
  return RunNativePairing(
      [&](const OwnerStore& owner, const DesktopIdentityKey& identity,
          const MacosPairingStore& store,
          const std::optional<MacosPairingDocument>& document, Record& record) {
    const auto requested_at = base::Time::Now().InMillisecondsSinceUnixEpoch();
    if (!record.pending || record.pending->proposal.setup_id != *setup ||
        base::NumberToString(record.pending->proposal.generation) != *generation ||
        record.pending->proposal.digest != *reviewed ||
        record.pending->proposal.expires_at <= requested_at) {
      return SettingsFailure("The Mac pairing proposal has changed or expired.");
    }
    const auto& entry = *record.pending;
    if (entry.approval) {
      return base::DictValue().Set("ok", true);
    }
    if (record.floor.tcc_epoch == std::numeric_limits<uint64_t>::max()) {
      return SettingsFailure("The Mac approval epoch is unavailable.");
    }
    const auto proposal =
        Fields<kProposalNames.size()>::Parse(entry.proposal.json, kProposalNames);
    const auto review = ReviewMaterial(entry);
    if (!proposal || !review || !review->FindList("requestedTargets")) {
      return SettingsFailure("The Mac pairing proposal could not be reviewed.");
    }
    std::string targets = "[";
    for (const auto& value : *review->FindList("requestedTargets")) {
      const auto& target = value.GetDict();
      const auto& bundle = *target.FindString("bundleId");
      const auto& reference = *target.FindString("targetRef");
      const auto digest = ReadMacosApplicationIdentity(bundle, std::nullopt);
      if (!digest || IsMacosProtectedApplication(bundle)) {
        return SettingsFailure("An approved app could not be verified.");
      }
      if (targets.size() > 1) {
        targets.push_back(',');
      }
      base::StrAppend(&targets, {R"({"target_ref":)", Quote(reference),
                                 R"(,"bundle_id":)", Quote(bundle),
                                 R"(,"application_identity_digest":)",
                                 Quote(*digest), "}"});
    }
    targets.push_back(']');
    const auto artifact = StageCuaArtifact(owner, base::FilePath(*binary));
    const auto before_tcc = base::Time::Now().InMillisecondsSinceUnixEpoch();
    if (!artifact || before_tcc >= entry.proposal.expires_at) {
      return SettingsFailure("The selected signed CuaDriver could not be staged.");
    }
    const MacosActionAuthority authority{.cua_binary_digest = artifact->digest,
                                          .cua_binary = artifact->executable};
    auto io = MacosPrivateIo::Start(
        owner, authority,
        base::TimeTicks::Now() +
            base::Milliseconds(entry.proposal.expires_at - before_tcc),
        -1, -1, base::ScopedClosureRunner());
    const auto tcc = io ? ObserveMacosCuaTccPolicy(*io) : std::nullopt;
    io.reset();
    const auto now = base::Time::Now().InMillisecondsSinceUnixEpoch();
    if (!tcc || now >= entry.proposal.expires_at) {
      return SettingsFailure("Grant Accessibility to CuaDriver before approval.");
    }
    const auto epoch = base::NumberToString(record.floor.tcc_epoch + 1);
    const auto approved = base::NumberToString(now);
    const auto expires = base::NumberToString(entry.proposal.expires_at);
    const auto host = Quote(record.floor.host_identity_digest);
    const auto quoted_schema = Quote(kPairing);
    const auto quoted_proposal = Quote(entry.proposal.digest);
    const auto quoted_binary = Quote(artifact->digest);
    const auto quoted_tcc = Quote(*tcc);
    const auto key = Quote(identity.metadata().key_id);
    std::array<std::string_view, kApprovalNames.size()> fields = {
        quoted_schema, proposal->raw[1], proposal->raw[2], proposal->raw[4],
        proposal->raw[6], quoted_proposal, proposal->raw[7], proposal->raw[8],
        host, quoted_binary, quoted_tcc, epoch, targets, approved, expires,
        {}, key, {},
    };
    auto material = Serialize(base::span(kApprovalNames).first<15>(),
                              base::span(fields).first<15>());
    material.pop_back();
    base::StrAppend(&material, {R"(,"desktop_identity_key_id":)", key, "}"});
    const auto mac = Quote(MacosPairingMac(
        "magician.app-macos-host-pairing.approval.v1", material, entry.proposal.key));
    const auto signature = identity.SignCanonical(
        base::StrCat({R"(["magician.app-macos-desktop-identity.approval.v1",)",
                      material, ",", mac, "]"}));
    const auto path = base::WriteJson(artifact->executable.value());
    if (signature.empty() || !path) {
      return SettingsFailure("The Mac approval could not be signed.");
    }
    const auto signed_hex = Quote(signature);
    fields[15] = mac;
    fields[17] = signed_hex;
    const auto approval = Serialize(kApprovalNames, fields);
    const auto pending = base::StrCat({
        R"({"bootstrap":)", entry.bootstrap, R"(,"proposal":)", entry.proposal.json,
        R"(,"approval":)", approval, R"(,"cua_driver_binary":)", *path, "}"});
    record.raw[3] = epoch;
    record.raw[5] = pending;
    if (!WriteRecord(store, document, record, identity)) {
      return SettingsFailure("The Mac approval could not be saved.");
    }
    return base::DictValue().Set("ok", true);
  });
}

base::DictValue RevokeMacosPairingSettings() {
  const auto coordination = OpenDesktopCuaCoordination();
  if (!coordination) {
    return SettingsFailure("The browser Apps owner is unavailable.");
  }
  const auto marker = coordination->Read(kOwnerMarker, 16);
  if (!marker.has_value() || !*marker ||
      base::TrimWhitespaceASCII(**marker, base::TRIM_ALL) != "browser") {
    return SettingsFailure("The browser Apps owner is unavailable.");
  }
  auto revocation = BeginBrowserMacosRevocation();
  if (!revocation) {
    return SettingsFailure("Mac app revocation is already in progress.");
  }
  const bool fenced = SetMacosRevocationPending(*coordination, true);
  RequestBrowserAppsStop();
  if (!fenced) {
    return SettingsFailure("Actions are blocked. The revocation could not be recorded.");
  }
  return RunNativePairing(
      [](const OwnerStore& owner, const DesktopIdentityKey& identity,
         const MacosPairingStore& store,
         const std::optional<MacosPairingDocument>& document, Record& record) {
    const auto complete = [&](std::string_view floor) {
      if (!SetMacosRevocationPending(owner.coordination(), false)) {
        return SettingsFailure("Mac access is blocked. Retry saving the final revocation state.");
      }
      CompleteBrowserMacosRevocation();
      return base::DictValue().Set("ok", true).Set("generationFloor", floor);
    };
    const auto* entry = record.pending ? &*record.pending
                                       : record.active ? &*record.active : nullptr;
    if (!entry) {
      return complete(base::NumberToString(record.floor.generation));
    }
    const auto revoked = SignRevoked(
        *entry, identity, base::Time::Now().InMillisecondsSinceUnixEpoch());
    if (!revoked) {
      return SettingsFailure("The Mac revocation could not be signed.");
    }
    const auto floor = base::NumberToString(entry->proposal.generation + 1);
    record.raw[2] = floor;
    record.raw[4] = "null";
    record.raw[5] = "null";
    record.raw[6] = *revoked;
    record.raw[7] = "null";
    if (!WriteRecord(store, document, record, identity)) {
      return SettingsFailure("The Mac revocation could not be saved.");
    }
    return complete(floor);
  }, /*revoking=*/true);
}

base::DictValue ResetMacosPairingSettings(const base::DictValue& args) {
  const auto* challenge_dict = args.FindDict("challenge");
  const auto* host = args.FindString("expectedHostIdentityDigest");
  const auto* floor = args.FindString("expectedGenerationFloor");
  const auto* desktop = args.FindString("expectedDesktopIdentityDigest");
  if (args.size() != 4u || !challenge_dict || !host || !floor || !desktop) {
    return SettingsFailure("Review the exact Mac recovery challenge first.");
  }
  return RunNativePairing(
      [&](const OwnerStore&, const DesktopIdentityKey& identity,
          const MacosPairingStore& store,
          const std::optional<MacosPairingDocument>& document, Record& record) {
    constexpr auto kChallenge = std::to_array<std::string_view>(
        {"schema", "scope_binding_ref", "reset_nonce", "issued_at_ms", "expires_at_ms"});
    const auto input = base::WriteJsonWithOptions(
        *challenge_dict, base::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
    const auto challenge = input ? Fields<kChallenge.size()>::Parse(*input, kChallenge)
                                 : std::nullopt;
    const auto& meta = identity.metadata();
    const auto token = [](std::string_view text) {
      return !text.empty() && text.size() <= 192 &&
             std::ranges::all_of(text, [](char ch) {
               return base::IsAsciiAlphaNumeric(ch) ||
                      std::string_view("_-.:/@#").contains(ch);
             });
    };
    if (!challenge || challenge->Text("schema") != kPairing ||
        !token(challenge->Text("scope_binding_ref")) ||
        !token(challenge->Text("reset_nonce")) || record.active ||
        record.pending || record.floor.generation == 0 ||
        *floor != base::NumberToString(record.floor.generation) ||
        *host != record.floor.host_identity_digest || *desktop != meta.fingerprint) {
      return SettingsFailure("The Mac recovery context has changed.");
    }
    const auto canonical = Serialize(kChallenge, challenge->raw);
    if (!Absent(record.raw[8])) {
      constexpr auto kAnchor =
          std::to_array<std::string_view>({"challenge", "acknowledgment"});
      const auto retained = Fields<kAnchor.size()>::Parse(record.raw[8], kAnchor);
      if (retained && retained->raw[0] == canonical) {
        auto ack = base::JSONReader::ReadDict(retained->raw[1], base::JSON_PARSE_RFC);
        if (ack) {
          return base::DictValue().Set("ok", true).Set(
              "acknowledgmentJson", retained->raw[1]);
        }
      }
    }
    const auto now = base::Time::Now().InMillisecondsSinceUnixEpoch();
    const auto issued = challenge->Time(3);
    const auto expires = challenge->Time(4);
    if (!issued || !expires || *issued > now || *expires <= now ||
        *expires - *issued > 120000) {
      return SettingsFailure("The Mac recovery challenge has expired.");
    }
    std::string acknowledgment = base::StrCat({
        R"({"schema":")", kPairing, R"(","challenge_digest":)", Quote(Digest(canonical)),
        R"(,"scope_binding_ref":)", challenge->raw[1],
        R"(,"host_identity_digest":)", Quote(*host),
        R"(,"desktop_identity_key_id":)", Quote(meta.key_id),
        R"(,"desktop_identity_public_key_hex":)", Quote(meta.public_key_hex),
        R"(,"desktop_identity_digest":)", Quote(meta.fingerprint),
        R"(,"prior_generation_floor":)", *floor,
        R"(,"approved_at_ms":)", base::NumberToString(now), "}"});
    const auto signature = identity.SignCanonical(base::StrCat(
        {R"(["magician.app-macos-desktop-identity.reset-ack.v1",)", acknowledgment, "]"}));
    if (signature.empty()) {
      return SettingsFailure("The Mac reset acknowledgment could not be signed.");
    }
    acknowledgment.pop_back();
    base::StrAppend(&acknowledgment,
                    {R"(,"desktop_identity_signature_hex":)", Quote(signature), "}"});
    const auto anchor = base::StrCat({R"({"challenge":)", canonical,
                                     R"(,"acknowledgment":)", acknowledgment, "}"});
    record.raw[6] = "null";
    record.raw[7] = "null";
    record.raw[8] = anchor;
    if (!WriteRecord(store, document, record, identity)) {
      return SettingsFailure("The Mac recovery acknowledgment could not be saved.");
    }
    return base::DictValue().Set("ok", true).Set(
        "acknowledgmentJson", std::move(acknowledgment));
  });
}

}  // namespace magican::apps_owner
