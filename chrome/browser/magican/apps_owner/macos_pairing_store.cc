// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_pairing_store.h"

#include <utility>

#include "base/strings/string_util.h"
#include "chrome/browser/magican/credential/credential_policy.h"

namespace magican::apps_owner {
namespace {

constexpr char kPairingFile[] = "app-macos-host-pairing.json";
constexpr size_t kMaxPairingBytes = 512 * 1024;

std::optional<MacosPairingFloor> ReadVerifiedFloor(
    MacosPairingStore::Verify verify,
    std::string_view document) {
  if (document.empty() || document.size() > kMaxPairingBytes) {
    return std::nullopt;
  }
  auto floor = verify(document);
  if (!floor || floor->host_identity_digest.size() != 71 ||
      !floor->host_identity_digest.starts_with("blake3:") ||
      !base::ContainsOnlyChars(
          std::string_view(floor->host_identity_digest).substr(7),
          "0123456789abcdef")) {
    return std::nullopt;
  }
  return floor;
}

}  // namespace

MacosPairingStore::MacosPairingStore(base::ScopedFD lease,
                                     StateDirectory directory)
    : lease_(std::move(lease)), directory_(std::move(directory)) {}

MacosPairingStore::MacosPairingStore(MacosPairingStore&&) = default;
MacosPairingStore::~MacosPairingStore() = default;

base::expected<MacosPairingStore, StoreError> MacosPairingStore::Open(
    const OwnerStore& owner) {
  auto lease = owner.HoldLease();
  if (!lease.is_valid()) {
    return base::unexpected(StoreError::kUnavailable);
  }
  auto directory = owner.app_data().Duplicate();
  if (!directory) {
    return base::unexpected(directory.error());
  }
  return MacosPairingStore(std::move(lease), std::move(*directory));
}

base::expected<std::optional<MacosPairingDocument>, StoreError>
MacosPairingStore::Load(Verify verify) const {
  if (!lease_.is_valid()) {
    return base::unexpected(StoreError::kUnavailable);
  }
  auto document = directory_.Read(kPairingFile, kMaxPairingBytes);
  if (!document.has_value()) {
    return base::unexpected(document.error());
  }
  if (!*document) {
    return std::optional<MacosPairingDocument>();
  }
  auto floor = ReadVerifiedFloor(verify, **document);
  if (!floor) {
    return base::unexpected(StoreError::kInvalid);
  }
  std::string digest = credential::Blake3DocumentHex(**document);
  return std::optional(MacosPairingDocument{
      std::move(**document), std::move(digest), std::move(*floor)});
}

base::expected<MacosPairingDocument, StoreError> MacosPairingStore::Replace(
    std::optional<std::string_view> previous_digest,
    std::string_view next_json,
    Verify verify,
    bool trusted_settings_initialization) const {
  auto next_floor = ReadVerifiedFloor(verify, next_json);
  if (!next_floor) {
    return base::unexpected(StoreError::kInvalid);
  }
  const auto current = Load(verify);
  if (!current.has_value()) {
    return base::unexpected(current.error());
  }
  if (previous_digest.has_value() != current->has_value() ||
      (*current && *previous_digest != (**current).digest)) {
    return base::unexpected(StoreError::kBusy);
  }
  if (*current) {
    const auto& prior = (**current).floor;
    if (next_floor->host_identity_digest != prior.host_identity_digest ||
        next_floor->generation < prior.generation ||
        next_floor->tcc_epoch < prior.tcc_epoch) {
      return base::unexpected(StoreError::kInvalid);
    }
  } else if (!trusted_settings_initialization || next_floor->generation != 0 ||
             next_floor->tcc_epoch != 0) {
    return base::unexpected(StoreError::kWrongOwner);
  }

  auto replaced = directory_.Replace(kPairingFile, next_json, kMaxPairingBytes);
  if (!replaced) {
    return base::unexpected(replaced.error());
  }
  return MacosPairingDocument{std::string(next_json),
                              credential::Blake3DocumentHex(next_json),
                              std::move(*next_floor)};
}

}  // namespace magican::apps_owner
