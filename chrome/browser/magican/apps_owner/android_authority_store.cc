// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_authority_store.h"

#include <algorithm>
#include <limits>
#include <utility>

#include "base/containers/span.h"
#include "base/numerics/byte_conversions.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "crypto/secure_util.h"

namespace magican::apps_owner {
namespace {

using namespace std::literals;

constexpr size_t kMaxDocument = 2 * 1024 * 1024;
constexpr size_t kMaxAnchor = 4096;
constexpr char kAndroidOwnerDirectory[] = "app-android-owner-v1";
constexpr char kAuthority[] = "authority.json";
constexpr char kStaged[] = "authority.staged.json";
constexpr auto kDocumentDomain =
    "magician.desktop.android-owner-document.v1\0"sv;
constexpr auto kAccountDomain =
    "magician.desktop.android-owner-anchor-account.v1\0"sv;
constexpr auto kAnchorPrefix =
    R"({"schema":"magician.desktop.android-owner-anchor.v1","desktop_identity_digest":")"sv;

std::string DomainDigest(std::string_view domain, std::string_view bytes) {
  const auto count = base::U64ToLittleEndian(bytes.size());
  credential::Blake3Hasher hasher;
  hasher.Update(base::as_byte_span(domain));
  hasher.Update(count);
  hasher.Update(base::as_byte_span(bytes));
  return hasher.FinalHex();
}

bool ValidDigest(std::string_view value) {
  return value.size() == 71 && value.starts_with("blake3:") &&
         std::ranges::all_of(value.substr(7), [](char ch) {
           return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
         });
}

bool Consume(std::string_view& input, std::string_view prefix) {
  if (!input.starts_with(prefix)) {
    return false;
  }
  input.remove_prefix(prefix.size());
  return true;
}

std::optional<std::string> ReadDigest(std::string_view& input) {
  const auto end = input.find('"');
  const auto text = input.substr(0, end);
  if (end == std::string_view::npos || !ValidDigest(text)) {
    return std::nullopt;
  }
  input.remove_prefix(end + 1);
  return std::string(text);
}

bool ReadPoint(std::string_view& input,
               std::optional<AndroidAnchorPoint>& out) {
  if (Consume(input, "null")) {
    return true;
  }
  if (!Consume(input, R"({"generation":)")) {
    return false;
  }
  const auto end_number = input.find(',');
  if (end_number == std::string_view::npos) {
    return false;
  }
  const auto generation = input.substr(0, end_number);
  uint64_t number = 0;
  if (!base::StringToUint64(generation, &number) || number == 0 ||
      base::NumberToString(number) != generation) {
    return false;
  }
  input.remove_prefix(end_number);
  if (!Consume(input, R"(,"document_digest":")")) {
    return false;
  }
  auto digest = ReadDigest(input);
  if (!digest || !Consume(input, "}")) {
    return false;
  }
  out = AndroidAnchorPoint{number, std::move(*digest)};
  return true;
}

std::string EncodePoint(const std::optional<AndroidAnchorPoint>& point) {
  if (!point) {
    return "null";
  }
  return base::StrCat(
      {R"({"generation":)", base::NumberToString(point->generation),
       R"(,"document_digest":")", point->document_digest, R"("})"});
}

bool Match(const std::optional<std::string>& data,
           const AndroidAnchorPoint& point) {
  return data && AndroidAuthorityDocumentDigest(*data) == point.document_digest;
}

bool SaveAnchor(std::string_view account,
                const AndroidAnchor& anchor,
                bool allow_ui) {
  auto encoded = EncodeAndroidAnchor(anchor);
  const bool result = credential::StoreGenericPassword(
      credential::kAndroidOwnerService, account, encoded, allow_ui);
  crypto::SecureZeroBuffer(base::as_writable_byte_span(encoded));
  return result;
}

}  // namespace

std::string AndroidAuthorityDocumentDigest(std::string_view document) {
  return base::StrCat({"blake3:", DomainDigest(kDocumentDomain, document)});
}

std::string AndroidOwnerAnchorAccount(
    const base::FilePath& canonical_directory) {
  return base::StrCat(
      {"authority-",
       DomainDigest(kAccountDomain, canonical_directory.value())});
}

std::optional<AndroidAnchor> DecodeAndroidAnchor(std::string_view encoded) {
  if (encoded.size() > kMaxAnchor || !Consume(encoded, kAnchorPrefix)) {
    return std::nullopt;
  }
  auto identity = ReadDigest(encoded);
  if (!identity || !Consume(encoded, R"(,"committed":)")) {
    return std::nullopt;
  }
  AndroidAnchor result{.desktop_identity_digest = std::move(*identity),
                       .committed = std::nullopt,
                       .pending = std::nullopt};
  if (!ReadPoint(encoded, result.committed) ||
      !Consume(encoded, R"(,"pending":)") ||
      !ReadPoint(encoded, result.pending) || encoded != "}") {
    return std::nullopt;
  }
  const uint64_t floor = result.committed ? result.committed->generation : 0;
  if ((!result.pending && !result.committed) ||
      (result.pending && (floor == std::numeric_limits<uint64_t>::max() ||
                          result.pending->generation != floor + 1))) {
    return std::nullopt;
  }
  return result;
}

std::string EncodeAndroidAnchor(const AndroidAnchor& anchor) {
  return base::StrCat({kAnchorPrefix, anchor.desktop_identity_digest,
                       R"(","committed":)", EncodePoint(anchor.committed),
                       R"(,"pending":)", EncodePoint(anchor.pending), "}"});
}

AndroidAuthorityStore::AndroidAuthorityStore(
    base::ScopedFD lease,
    StateDirectory directory,
    std::string account,
    std::string desktop_identity_digest)
    : lease_(std::move(lease)),
      directory_(std::move(directory)),
      account_(std::move(account)),
      desktop_identity_digest_(std::move(desktop_identity_digest)) {}

AndroidAuthorityStore::~AndroidAuthorityStore() = default;
AndroidAuthorityStore::AndroidAuthorityStore(AndroidAuthorityStore&&) = default;

base::expected<AndroidAuthorityStore, StoreError> AndroidAuthorityStore::Open(
    const OwnerStore& owner,
    std::string_view desktop_identity_digest) {
  if (!ValidDigest(desktop_identity_digest)) {
    return base::unexpected(StoreError::kInvalid);
  }
  auto lease = owner.HoldLease();
  if (!lease.is_valid()) {
    return base::unexpected(StoreError::kUnavailable);
  }
  auto directory = owner.app_data().OpenPrivateChild(kAndroidOwnerDirectory,
                                                     /*create=*/true);
  if (!directory) {
    return base::unexpected(directory.error());
  }
  const auto canonical = directory->CanonicalPath();
  if (!canonical) {
    return base::unexpected(canonical.error());
  }
  auto account = AndroidOwnerAnchorAccount(*canonical);
  return AndroidAuthorityStore(std::move(lease), std::move(*directory),
                               std::move(account),
                               std::string(desktop_identity_digest));
}

base::expected<std::optional<AndroidAuthorityDocument>, StoreError>
AndroidAuthorityStore::Recover(VerifyDocument verify,
                               bool trusted_settings_confirmation) const {
  if (!lease_.is_valid()) {
    return base::unexpected(StoreError::kUnavailable);
  }
  auto item =
      credential::CopyGenericPassword(credential::kAndroidOwnerService,
                                      account_, trusted_settings_confirmation);
  if (!item.has_value()) {
    return base::unexpected(StoreError::kUnavailable);
  }
  auto main = directory_.Read(kAuthority, kMaxDocument);
  if (!main.has_value()) {
    return base::unexpected(main.error());
  }
  if (!*item) {
    if (*main) {
      return base::unexpected(StoreError::kInvalid);
    }
    return std::nullopt;
  }
  auto anchor = DecodeAndroidAnchor(**item);
  crypto::SecureZeroBuffer(base::as_writable_byte_span(**item));
  if (!anchor || anchor->desktop_identity_digest != desktop_identity_digest_) {
    return base::unexpected(StoreError::kInvalid);
  }

  if (!anchor->pending) {
    const auto& point = *anchor->committed;
    if (!Match(*main, point) || !verify(**main, point.generation)) {
      return base::unexpected(StoreError::kInvalid);
    }
    return std::optional(
        AndroidAuthorityDocument{point.generation, std::move(**main)});
  }

  const auto& point = *anchor->pending;
  if (Match(*main, point)) {
    if (!verify(**main, point.generation) || !directory_.Sync()) {
      return base::unexpected(StoreError::kInvalid);
    }
  } else {
    auto staged = directory_.Read(kStaged, kMaxDocument);
    if (!staged.has_value() || !Match(*staged, point) ||
        (anchor->committed ? !Match(*main, *anchor->committed)
                           : main->has_value()) ||
        !verify(**staged, point.generation)) {
      return base::unexpected(StoreError::kInvalid);
    }
    if (!directory_.Replace(kAuthority, **staged, kMaxDocument)) {
      return base::unexpected(StoreError::kUnavailable);
    }
    *main = std::move(*staged);
  }

  const uint64_t generation = point.generation;
  anchor->committed = std::move(anchor->pending);
  anchor->pending.reset();
  if (!SaveAnchor(account_, *anchor, trusted_settings_confirmation)) {
    return base::unexpected(StoreError::kUnavailable);
  }
  return std::optional(AndroidAuthorityDocument{generation, std::move(**main)});
}

base::expected<void, StoreError> AndroidAuthorityStore::Commit(
    std::string_view next,
    uint64_t generation,
    VerifyDocument verify,
    bool trusted_settings_confirmation) const {
  const auto current = Recover(verify, trusted_settings_confirmation);
  if (!current.has_value()) {
    return base::unexpected(current.error());
  }
  const uint64_t floor = *current ? (**current).generation : 0;
  if (floor == std::numeric_limits<uint64_t>::max() ||
      generation != floor + 1 || next.empty() || next.size() > kMaxDocument ||
      !verify(next, generation)) {
    return base::unexpected(StoreError::kInvalid);
  }
  AndroidAnchor anchor{
      .desktop_identity_digest = desktop_identity_digest_,
      .committed =
          *current
              ? std::optional(AndroidAnchorPoint{
                    floor, AndroidAuthorityDocumentDigest((**current).json)})
              : std::nullopt,
      .pending =
          AndroidAnchorPoint{generation, AndroidAuthorityDocumentDigest(next)},
  };
  if (!directory_.Replace(kStaged, next, kMaxDocument) ||
      !SaveAnchor(account_, anchor, trusted_settings_confirmation) ||
      !directory_.Replace(kAuthority, next, kMaxDocument)) {
    return base::unexpected(StoreError::kUnavailable);
  }
  anchor.committed = std::move(anchor.pending);
  anchor.pending.reset();
  if (!SaveAnchor(account_, anchor, trusted_settings_confirmation)) {
    return base::unexpected(StoreError::kUnavailable);
  }
  return base::ok();
}

}  // namespace magican::apps_owner
