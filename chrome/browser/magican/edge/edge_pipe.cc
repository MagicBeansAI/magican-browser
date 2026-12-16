// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_pipe.h"

#include <algorithm>
#include <array>
#include <string>

#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/uuid.h"
#include "chrome/browser/magican/edge/edge_enrollment.h"
#include "crypto/hmac.h"
#include "net/base/ip_address.h"
#include "url/origin.h"

namespace magican::edge {
namespace {

constexpr size_t kMaxSelectionBytes = 24 * 1024;
constexpr std::string_view kSealDomain = "magican:edge:iroh-selection:v1:";

bool IsPeerKey(std::string_view key) {
  constexpr std::string_view kPrefix = "did:key:z";
  static constexpr std::string_view kAlphabet =
      "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
  return key.starts_with(kPrefix) && key.size() == kPrefix.size() + 47 &&
         std::ranges::all_of(key.substr(kPrefix.size()), [](char ch) {
           return kAlphabet.find(ch) != std::string_view::npos;
         });
}

std::optional<iroh::PipeTarget> ParseReach(const base::DictValue& reach,
                                           std::string_view local_peer_key) {
  const auto* server = reach.FindString("server_id");
  const auto* peer = reach.FindDict("peer");
  const auto* node = peer ? peer->FindString("node_id") : nullptr;
  if (!server || !node || !IsPeerKey(*node) || !IsPeerKey(local_peer_key)) {
    return std::nullopt;
  }
  auto target = iroh::TargetForPairedReach(
      reach, {*server, *node, std::string(local_peer_key)});
  if (!target.has_value()) {
    return std::nullopt;
  }
  return std::move(target.value());
}

std::optional<base::DictValue> ReadDeviceReach(std::string_view response,
                                               const EdgePairingKey& pairing) {
  if (response.size() > kMaxSelectionBytes ||
      !IsRemoteEdgeOrigin(*pairing.origin)) {
    return std::nullopt;
  }
  auto body = base::JSONReader::ReadDict(response, base::JSON_PARSE_RFC);
  auto* reach = body ? body->FindDict("reach") : nullptr;
  const auto* device = body ? body->FindString("device_id") : nullptr;
  const auto* workspace = body ? body->FindString("workspace") : nullptr;
  if (!reach || !device || *device != pairing.device_id || !workspace ||
      *workspace != pairing.workspace) {
    return std::nullopt;
  }
  return std::move(*reach);
}

std::optional<base::DictValue> ReadPairedReach(std::string_view response,
                                               const EdgePairingKey& pairing) {
  auto reach = ReadDeviceReach(response, pairing);
  const auto* public_origin =
      reach ? reach->FindString("public_origin") : nullptr;
  if (!public_origin ||
      *public_origin != url::Origin::Create(*pairing.origin).Serialize()) {
    return std::nullopt;
  }
  return reach;
}

bool HasLanRoute(const base::DictValue& reach) {
  const auto* advertised = reach.FindString("lan_origin");
  if (!advertised || advertised->size() > 256) {
    return false;
  }
  GURL origin(*advertised);
  net::IPAddress address;
  return origin.SchemeIs("http") &&
         origin == url::Origin::Create(origin).GetURL() &&
         address.AssignFromIPLiteral(origin.HostNoBrackets()) &&
         !address.IsLoopback() && !address.IsZero() && !address.IsMulticast() &&
         !address.IsPubliclyRoutable();
}

}  // namespace

std::optional<EdgeRouteAdvertisement> ParseEdgeRouteAdvertisement(
    std::string_view response,
    const EdgePairingKey& pairing,
    std::string_view pinned_server_id,
    std::string_view pinned_peer_node) {
  auto reach = ReadDeviceReach(response, pairing);
  const auto* server = reach ? reach->FindString("server_id") : nullptr;
  if (!server || reach->FindInt("version") != 1 ||
      !base::Uuid::ParseLowercase(*server).is_valid() ||
      (!pinned_server_id.empty() && *server != pinned_server_id)) {
    return std::nullopt;
  }
  const auto* public_origin = reach->Find("public_origin");
  const bool https = public_origin && !public_origin->is_none();
  if (https && (!public_origin->is_string() ||
                public_origin->GetString() !=
                    url::Origin::Create(*pairing.origin).Serialize())) {
    return std::nullopt;
  }

  const auto* peer = reach->FindDict("peer");
  const auto* node = peer ? peer->FindString("node_id") : nullptr;
  // Check the reach address shape using the same parser that the actual pipe
  // uses. This read neither provisions nor binds a local key.
  const bool peer_available =
      node && IsPeerKey(*node) &&
      (pinned_peer_node.empty() || *node == pinned_peer_node) &&
      iroh::TargetForPairedReach(*reach, {*server, *node, *node}).has_value();
  return EdgeRouteAdvertisement{*server, HasLanRoute(*reach), https,
                                peer_available};
}

std::optional<iroh::PipeTarget> ParseEdgePairedReach(
    std::string_view response,
    std::string_view local_peer_key,
    const EdgePairingKey& pairing) {
  auto reach = ReadPairedReach(response, pairing);
  return reach ? ParseReach(*reach, local_peer_key) : std::nullopt;
}

base::expected<iroh::PipeTarget, iroh::PipeReachError> ParsePinnedEdgeReach(
    std::string_view response,
    const iroh::PipeTarget& pinned,
    const EdgePairingKey& pairing) {
  auto reach = ReadPairedReach(response, pairing);
  if (!reach) {
    return base::unexpected(iroh::PipeReachError::kInvalidReach);
  }
  if (const auto* peer = reach->FindDict("peer")) {
    const auto* node = peer->FindString("node_id");
    if (!node || !IsPeerKey(*node)) {
      return base::unexpected(iroh::PipeReachError::kInvalidReach);
    }
  }
  return iroh::TargetForPairedReach(
      *reach, {pinned.server_id, pinned.peer_node_id, pinned.paired_local_key});
}

base::DictValue EdgeReachForTarget(const iroh::PipeTarget& target) {
  base::ListValue direct;
  for (const auto& address : target.direct) {
    direct.Append(address);
  }
  base::ListValue relays;
  for (const auto& relay : target.relays) {
    relays.Append(relay);
  }
  return base::DictValue()
      .Set("version", 1)
      .Set("server_id", target.server_id)
      .Set("peer_status", "available")
      .Set("peer", base::DictValue()
                       .Set("node_id", target.peer_node_id)
                       .Set("direct_addrs", std::move(direct))
                       .Set("relay_urls", std::move(relays)));
}

std::optional<base::DictValue> SealEdgePipeTarget(
    const iroh::PipeTarget& target,
    const EdgePairingKey& pairing) {
  if (!IsRemoteEdgeOrigin(*pairing.origin) || pairing.bearer.empty()) {
    return std::nullopt;
  }
  auto document =
      base::WriteJson(base::DictValue()
                          .Set("origin", pairing.origin->spec())
                          .Set("workspace", pairing.workspace)
                          .Set("device_id", pairing.device_id)
                          .Set("local_peer_key", target.paired_local_key)
                          .Set("reach", EdgeReachForTarget(target)));
  if (!document || document->size() > kMaxSelectionBytes) {
    return std::nullopt;
  }
  const auto message = base::StrCat({kSealDomain, *document});
  return base::DictValue()
      .Set("selection", std::move(*document))
      .Set("mac", base::HexEncodeLower(crypto::hmac::SignSha256(
                      base::as_byte_span(pairing.bearer),
                      base::as_byte_span(message))));
}

std::optional<iroh::PipeTarget> OpenEdgePipeTarget(
    const base::DictValue& record,
    const EdgePairingKey& pairing) {
  const auto* document = record.FindString("selection");
  const auto* mac = record.FindString("mac");
  std::array<uint8_t, crypto::hash::kSha256Size> expected;
  if (!document || document->size() > kMaxSelectionBytes || !mac ||
      !base::HexStringToSpan(*mac, expected) || pairing.bearer.empty()) {
    return std::nullopt;
  }
  const auto message = base::StrCat({kSealDomain, *document});
  if (!crypto::hmac::VerifySha256(base::as_byte_span(pairing.bearer),
                                  base::as_byte_span(message), expected)) {
    return std::nullopt;
  }
  const auto fields =
      base::JSONReader::ReadDict(*document, base::JSON_PARSE_RFC);
  if (!fields) {
    return std::nullopt;
  }
  const auto* origin = fields->FindString("origin");
  const auto* workspace = fields->FindString("workspace");
  const auto* device = fields->FindString("device_id");
  const auto* local_key = fields->FindString("local_peer_key");
  const auto* reach = fields->FindDict("reach");
  if (!origin || *origin != pairing.origin->spec() || !workspace ||
      *workspace != pairing.workspace || !device ||
      *device != pairing.device_id || !local_key || !reach) {
    return std::nullopt;
  }
  return ParseReach(*reach, *local_key);
}

std::optional<base::DictValue> SealEdgePipeTargetForOwner(
    const iroh::PipeTarget& target, const EdgePairingKey& pairing,
    std::string_view principal, const base::FilePath& owner) {
  if (principal.empty() || principal.size() > 160 || !owner.IsAbsolute() ||
      owner.ReferencesParent())
    return std::nullopt;
  auto record = SealEdgePipeTarget(target, pairing);
  if (!record)
    return std::nullopt;
  auto body = base::WriteJson(base::DictValue()
      .Set("domain", "magican:edge:owner-selection:v1")
      .Set("owner", owner.AsUTF8Unsafe())
      .Set("principal", principal)
      .Set("selection", *record->FindString("selection"))
      .Set("mac", *record->FindString("mac")));
  if (!body || body->size() > kMaxSelectionBytes + 2048)
    return std::nullopt;
  record->Set("principal", principal);
  record->Set("workspace", pairing.workspace);
  record->Set("device_id", pairing.device_id);
  record->Set("origin", pairing.origin->spec());
  record->Set("owner", owner.AsUTF8Unsafe());
  record->Set("owner_mac", base::HexEncodeLower(crypto::hmac::SignSha256(
      base::as_byte_span(pairing.bearer), base::as_byte_span(*body))));
  return record;
}

std::optional<iroh::PipeTarget> OpenEdgePipeTargetForOwner(
    const base::DictValue& record, const EdgePairingKey& pairing,
    std::string_view principal, const base::FilePath& owner) {
  const auto* saved_owner = record.FindString("owner");
  const auto* saved_principal = record.FindString("principal");
  const auto* saved_workspace = record.FindString("workspace");
  const auto* saved_device = record.FindString("device_id");
  const auto* saved_origin = record.FindString("origin");
  const auto* document = record.FindString("selection");
  const auto* mac = record.FindString("mac");
  const auto* owner_mac = record.FindString("owner_mac");
  std::array<uint8_t, crypto::hash::kSha256Size> expected;
  if (!owner.IsAbsolute() || owner.ReferencesParent() || principal.empty() ||
      !saved_owner || *saved_owner != owner.AsUTF8Unsafe() || !saved_principal ||
      *saved_principal != principal || !saved_workspace ||
      *saved_workspace != pairing.workspace || !saved_device ||
      *saved_device != pairing.device_id || !saved_origin ||
      *saved_origin != pairing.origin->spec() || !document || !mac || !owner_mac ||
      !base::HexStringToSpan(*owner_mac, expected) || pairing.bearer.empty())
    return std::nullopt;
  auto body = base::WriteJson(base::DictValue()
      .Set("domain", "magican:edge:owner-selection:v1")
      .Set("owner", *saved_owner).Set("principal", *saved_principal)
      .Set("selection", *document).Set("mac", *mac));
  if (!body || body->size() > kMaxSelectionBytes + 2048 ||
      !crypto::hmac::VerifySha256(base::as_byte_span(pairing.bearer),
                                  base::as_byte_span(*body), expected))
    return std::nullopt;
  return OpenEdgePipeTarget(record, pairing);
}

bool IsPrivatePipeOrigin(const GURL& origin) {
  return origin.is_valid() && origin.SchemeIs("http") &&
         origin.host() == "127.0.0.1" && origin.IntPort() > 0 &&
         origin == url::Origin::Create(origin).GetURL();
}

bool LeaseMatchesEdgeTarget(const iroh::VerifiedPipeLease& lease,
                            const iroh::PipeTarget& target) {
  return lease.IsLive() && lease.generation() != 0 &&
         lease.server_id() == target.server_id &&
         lease.peer_node_id() == target.peer_node_id &&
         IsPrivatePipeOrigin(lease.effective_origin());
}

}  // namespace magican::edge
