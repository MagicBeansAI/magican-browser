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
#include "base/json/json_reader.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "chrome/browser/magican/apps_owner/closed_object_json.h"
#include "chrome/browser/magican/apps_owner/cua_artifact.h"
#include "chrome/browser/magican/apps_owner/desktop_identity.h"
#include "chrome/browser/magican/apps_owner/macos_application_identity.h"
#include "chrome/browser/magican/apps_owner/macos_pairing_crypto.h"
#include "chrome/browser/magican/apps_owner/macos_pairing_finalization.h"
#include "chrome/browser/magican/apps_owner/macos_pairing_proposal.h"
#include "chrome/browser/magican/apps_owner/macos_pairing_status.h"
#include "chrome/browser/magican/apps_owner/macos_pairing_store.h"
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
  base::span<const std::string_view, N> names;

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
    return Fields{std::move(*object), raw, base::span(names)};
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
  const auto request = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  const auto revoked = Fields<kRevokedNames.size()>::Parse(receipt, kRevokedNames);
  if (!request || !revoked) {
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
  return document ? std::move(authority) : std::nullopt;
}

credential::AppsOwnerReply DispatchMacosPairing(
    const OwnerStore& owner,
    credential::AppsOwnerOperation operation,
    std::string_view body,
    const DesktopIdentityApproval* identity_approval,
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
  if (!document || !*document) {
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
    if (!identity_approval ||
        (record->pending && record->pending->proposal.expires_at > now_ms) ||
        (record->bootstrap && record->bootstrap->expires_at_ms > now_ms)) {
      return Refuse();
    }
    const auto attestation = AttestDesktopIdentity(
        body, *identity_approval, record->floor.host_identity_digest,
        *identity, now_ms);
    if (!attestation) {
      return Refuse();
    }
    const auto bootstrap = base::StrCat({R"({"challenge":)",
                                        attestation->challenge_json,
                                        R"(,"attestation":)",
                                        attestation->attestation_json, "}"});
    record->raw[5] = "null";
    record->raw[7] = bootstrap;
    return commit() ? AppsOwnerReply{200, attestation->attestation_json}
                    : Refuse();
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
    const auto finalized = SignMacosPairingFinalized(
        *finalization, binding, entry.proposal.key, *identity, now_ms);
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
  if ((record->pending && entry != &*record->pending) ||
      now_ms < entry->proposal.issued_at ||
      entry->proposal.generation == std::numeric_limits<uint64_t>::max()) {
    return Refuse();
  }
  const auto generation = base::NumberToString(entry->proposal.generation);
  std::string material = base::StrCat({
      R"({"schema":")", kPairing, R"(","setup_id":)", Quote(entry->proposal.setup_id),
      R"(,"generation":)", generation, R"(,"key_id":)", Quote(entry->proposal.key_id),
      R"(,"proposal_digest":)", Quote(entry->proposal.digest),
      R"(,"revoked_at_ms":)", base::NumberToString(now_ms), "}"});
  const auto mac = MacosPairingMac(
      "magician.app-macos-host-pairing.revoked.v1", material, entry->proposal.key);
  const auto key = Quote(identity->metadata().key_id);
  const auto signature = identity->SignCanonical(
      base::StrCat({R"(["magician.app-macos-desktop-identity.revoked.v1",)",
                    material, ",", Quote(mac), ",", key, "]"}));
  if (signature.empty()) {
    return Refuse();
  }
  material.pop_back();
  base::StrAppend(&material, {R"(,"signature":)", Quote(mac),
                             R"(,"desktop_identity_key_id":)", key,
                             R"(,"desktop_identity_signature_hex":)",
                             Quote(signature), "}"});
  const auto floor = base::NumberToString(entry->proposal.generation + 1);
  record->raw[2] = floor;
  record->raw[4] = "null";
  record->raw[5] = "null";
  record->raw[6] = material;
  record->raw[7] = "null";
  return commit() ? Status("revoked", "revoked", material) : Refuse();
}

}  // namespace magican::apps_owner
