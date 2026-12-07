// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/app_update.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <utility>

#include "base/base64.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/notreached.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "crypto/keypair.h"
#include "crypto/sign.h"
#include "url/origin.h"
#include "url/url_constants.h"

namespace magican::runtime {
namespace {

constexpr int kAppUpdateRecordSchema = 1;
constexpr int kBoundAppUpdateRecordSchema = 2;
constexpr size_t kMaxAppUpdateRecordUrlChars = 2048;

bool IsReleaseVersion(const base::Version& version) {
  return version.IsValid() && version.components().size() == 4;
}

bool IsBundlePath(const base::FilePath& bundle) {
  return bundle.IsAbsolute() && !bundle.ReferencesParent() &&
         bundle == bundle.StripTrailingSeparators() &&
         bundle.MatchesFinalExtension(FILE_PATH_LITERAL(".app"));
}

using enum AppUpdatePhase;

std::string_view PhaseName(AppUpdatePhase phase) {
  switch (phase) {
    case kPreparing:
      return "preparing";
    case kReady:
      return "ready";
    case kSwapping:
      return "swapping";
    case kSwapped:
      return "swapped";
  }
  NOTREACHED();
}

std::optional<AppUpdatePhase> ParsePhase(std::string_view name) {
  for (const AppUpdatePhase phase : {kPreparing, kReady, kSwapping, kSwapped}) {
    if (PhaseName(phase) == name) {
      return phase;
    }
  }
  return std::nullopt;
}

}  // namespace

AppUpdateAsset::AppUpdateAsset(base::Version version,
                               GURL url,
                               int64_t size,
                               std::array<uint8_t, 32> sha256)
    : version(std::move(version)),
      url(std::move(url)),
      size(size),
      sha256(sha256) {}
AppUpdateAsset::AppUpdateAsset(const AppUpdateAsset&) = default;
AppUpdateAsset::AppUpdateAsset(AppUpdateAsset&&) = default;
AppUpdateAsset& AppUpdateAsset::operator=(const AppUpdateAsset&) = default;
AppUpdateAsset& AppUpdateAsset::operator=(AppUpdateAsset&&) = default;
AppUpdateAsset::~AppUpdateAsset() = default;

bool SameAppUpdateOffer(const AppUpdateAsset& asset,
                        const AppUpdateOfferMatch& expected) {
  return asset.version.IsValid() &&
         asset.version.GetString() == expected.version &&
         asset.url.is_valid() && asset.url == expected.url && asset.size > 0 &&
         asset.size == expected.size && asset.sha256 == expected.sha256;
}

bool AppUpdateKeyConfigured(base::span<const uint8_t, 32> public_key) {
  return std::ranges::any_of(public_key,
                             [](uint8_t byte) { return byte != 0; });
}

bool IsAppUpdateHttpsUrl(const GURL& url) {
  return url.is_valid() && url.SchemeIs(url::kHttpsScheme) && url.has_host() &&
         !url.has_username() && !url.has_password() && !url.has_ref();
}

bool IsAppUpdateAssetUrl(const GURL& url, const GURL& dmg_base) {
  // The configured base is a directory. Reject encoded path components so
  // decoding differences at the server cannot widen this prefix.
  return IsAppUpdateHttpsUrl(url) && IsAppUpdateHttpsUrl(dmg_base) &&
         !dmg_base.has_query() && dmg_base.path().ends_with('/') &&
         dmg_base.path().find('%') == std::string_view::npos &&
         url.path().find('%') == std::string_view::npos &&
         url::Origin::Create(dmg_base).IsSameOriginWith(url) &&
         url.path().starts_with(dmg_base.path()) &&
         url.path().size() > dmg_base.path().size();
}

base::expected<std::optional<AppUpdateAsset>, std::string> ReadAppUpdateFeed(
    std::string_view envelope,
    base::span<const uint8_t, 32> public_key,
    const GURL& dmg_base,
    const base::Version& running_version) {
  if (!AppUpdateKeyConfigured(public_key) || !running_version.IsValid()) {
    return base::unexpected("App updates are not configured.");
  }
  if (envelope.size() > kMaxAppUpdateFeedBytes) {
    return base::unexpected("The app update feed is too large.");
  }
  const auto outer = base::JSONReader::ReadDict(envelope, base::JSON_PARSE_RFC);
  const auto* payload = outer ? outer->FindString("payload") : nullptr;
  const auto* encoded = outer ? outer->FindString("signature") : nullptr;
  if (!payload || !encoded || outer->size() != 2) {
    return base::unexpected("The app update envelope is invalid.");
  }
  std::string signature;
  if (!base::Base64Decode(*encoded, &signature) || signature.size() != 64 ||
      !crypto::sign::Verify(
          crypto::sign::ED25519,
          crypto::keypair::PublicKey::FromEd25519PublicKey(public_key),
          base::as_byte_span(*payload), base::as_byte_span(signature))) {
    return base::unexpected("The app update signature is invalid.");
  }
  const auto fields =
      base::JSONReader::ReadDict(*payload, base::JSON_PARSE_RFC);
  if (!fields || fields->size() != 4) {
    return base::unexpected("The signed app update metadata is invalid.");
  }
  const auto* version_string = fields->FindString("version");
  const auto* url_string = fields->FindString("url");
  const auto* digest = fields->FindString("sha256");
  const auto size = fields->FindDouble("size");
  const base::Version version(version_string ? *version_string : "");
  const GURL url(url_string ? *url_string : "");
  std::array<uint8_t, 32> sha256;
  if (!IsReleaseVersion(version) || !IsAppUpdateAssetUrl(url, dmg_base) ||
      !size || *size < 1 || *size > kMaxAppUpdateDmgBytes ||
      *size != std::floor(*size) || !digest ||
      digest->size() != sha256.size() * 2 ||
      !base::HexStringToSpan(*digest, sha256)) {
    return base::unexpected("The signed app update metadata is invalid.");
  }
  if (version <= running_version) {
    return std::optional<AppUpdateAsset>();
  }
  return std::optional<AppUpdateAsset>(std::in_place, version, url,
                                       static_cast<int64_t>(*size), sha256);
}

std::optional<std::string_view> AppUpdatePreflightRefusal(
    const AppUpdatePreflight& facts) {
  if (!facts.mac) {
    return "In-place app updates require macOS.";
  }
  if (facts.from_disk_image || facts.read_only_volume) {
    return "Move Magican to a writable folder before installing the update.";
  }
  if (facts.translocated || !facts.real_bundle_path) {
    return "Open the installed copy of Magican before installing the update.";
  }
  if (!facts.writable_parent) {
    return "This account cannot replace Magican in its current folder.";
  }
  return std::nullopt;
}

AppUpdateRecord::AppUpdateRecord(AppUpdatePhase phase,
                                 base::Version version,
                                 base::FilePath bundle)
    : phase(phase), version(std::move(version)), bundle(std::move(bundle)) {}
AppUpdateRecord::AppUpdateRecord(const AppUpdateRecord&) = default;
AppUpdateRecord::AppUpdateRecord(AppUpdateRecord&&) = default;
AppUpdateRecord& AppUpdateRecord::operator=(const AppUpdateRecord&) = default;
AppUpdateRecord& AppUpdateRecord::operator=(AppUpdateRecord&&) = default;
AppUpdateRecord::~AppUpdateRecord() = default;

bool BindAppUpdateArtifact(AppUpdateRecord& record,
                           const AppUpdateAsset& asset) {
  record.artifact_bound = false;
  record.url = GURL();
  record.size = 0;
  record.sha256 = {};
  if (!IsReleaseVersion(record.version) || record.version != asset.version ||
      !IsAppUpdateHttpsUrl(asset.url) ||
      asset.url.spec().size() > kMaxAppUpdateRecordUrlChars || asset.size < 1 ||
      asset.size > kMaxAppUpdateDmgBytes) {
    return false;
  }
  record.url = asset.url;
  record.size = asset.size;
  record.sha256 = asset.sha256;
  record.artifact_bound = true;
  return true;
}

bool RecordBindsAppUpdateOffer(const AppUpdateRecord& record,
                               const AppUpdateAsset& asset) {
  return record.artifact_bound && record.version.IsValid() &&
         record.version == asset.version && IsAppUpdateHttpsUrl(record.url) &&
         record.url == asset.url && record.size > 0 &&
         record.size <= kMaxAppUpdateDmgBytes && record.size == asset.size &&
         record.sha256 == asset.sha256;
}

bool AppUpdateReceiptsBindSameOffer(const AppUpdateRecord& left,
                                    const AppUpdateRecord& right) {
  return left.artifact_bound && right.artifact_bound &&
         left.version.IsValid() && left.version == right.version &&
         left.bundle == right.bundle && IsAppUpdateHttpsUrl(left.url) &&
         left.url == right.url && left.size > 0 &&
         left.size <= kMaxAppUpdateDmgBytes && left.size == right.size &&
         left.sha256 == right.sha256;
}

base::FilePath AppUpdateRecordPath(const base::FilePath& support) {
  return support.AppendASCII("update").AppendASCII("browser-update.json");
}

base::FilePath AppUpdateStagedPath(const base::FilePath& bundle) {
  return bundle.AddExtensionASCII("update");
}

base::FilePath AppUpdatePreviousPath(const base::FilePath& bundle) {
  return bundle.AddExtensionASCII("previous");
}

std::optional<std::string> EncodeAppUpdateRecord(
    const AppUpdateRecord& record) {
  if (!IsReleaseVersion(record.version) || !IsBundlePath(record.bundle)) {
    return std::nullopt;
  }
  // Size is a decimal string. A JSON number would not preserve the canonical
  // digit check used for the offer the page sends back.
  base::DictValue dict;
  dict.Set("schema", record.artifact_bound ? kBoundAppUpdateRecordSchema
                                           : kAppUpdateRecordSchema);
  dict.Set("state", PhaseName(record.phase));
  dict.Set("version", record.version.GetString());
  dict.Set("bundle", record.bundle.value());
  if (record.artifact_bound) {
    if (!IsAppUpdateHttpsUrl(record.url) ||
        record.url.spec().size() > kMaxAppUpdateRecordUrlChars ||
        record.size < 1 || record.size > kMaxAppUpdateDmgBytes) {
      return std::nullopt;
    }
    dict.Set("url", record.url.spec());
    dict.Set("size", base::NumberToString(record.size));
    dict.Set("sha256", base::ToLowerASCII(base::HexEncode(record.sha256)));
  }
  return base::WriteJson(dict);
}

std::optional<AppUpdateRecord> DecodeAppUpdateRecord(std::string_view json) {
  if (json.size() > kMaxAppUpdateRecordBytes) {
    return std::nullopt;
  }
  const auto dict = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!dict) {
    return std::nullopt;
  }
  const auto schema = dict->FindInt("schema");
  const bool bound = schema == kBoundAppUpdateRecordSchema;
  if (dict->size() != (bound ? 7u : 4u) ||
      (schema != kAppUpdateRecordSchema && !bound)) {
    return std::nullopt;
  }
  const auto* state = dict->FindString("state");
  const auto* version_string = dict->FindString("version");
  const auto* bundle_string = dict->FindString("bundle");
  if (!state || !version_string || !bundle_string ||
      bundle_string->find('\0') != std::string::npos) {
    return std::nullopt;
  }
  const auto phase = ParsePhase(*state);
  base::Version version(*version_string);
  base::FilePath bundle(*bundle_string);
  if (!phase || !IsReleaseVersion(version) || !IsBundlePath(bundle)) {
    return std::nullopt;
  }
  AppUpdateRecord record(*phase, std::move(version), std::move(bundle));
  if (!bound) {
    return record;
  }
  const auto* url_text = dict->FindString("url");
  const auto* size_text = dict->FindString("size");
  const auto* digest = dict->FindString("sha256");
  if (!url_text || url_text->size() > kMaxAppUpdateRecordUrlChars ||
      !size_text || !digest) {
    return std::nullopt;
  }
  const GURL url(*url_text);
  int64_t size = 0;
  std::array<uint8_t, 32> sha256;
  if (!IsAppUpdateHttpsUrl(url) || url.spec() != *url_text ||
      !base::StringToInt64(*size_text, &size) ||
      base::NumberToString(size) != *size_text || size < 1 ||
      size > kMaxAppUpdateDmgBytes || digest->size() != sha256.size() * 2 ||
      !base::HexStringToSpan(*digest, sha256) ||
      base::ToLowerASCII(base::HexEncode(sha256)) != *digest) {
    return std::nullopt;
  }
  record.url = std::move(url);
  record.size = size;
  record.sha256 = sha256;
  record.artifact_bound = true;
  return record;
}

AppUpdateStageAction DecideAppUpdateStage(
    const AppUpdateRecord* prior,
    const base::Version& installed,
    const base::Version& offered,
    bool stage_exists,
    const std::optional<base::Version>& staged_version,
    const AppUpdateAsset* offered_artifact) {
  using enum AppUpdateStageAction;
  if (prior && prior->phase == AppUpdatePhase::kSwapped) {
    return kRefuse;
  }
  if (!stage_exists) {
    // An interrupted discard can leave an old ready receipt and no staged
    // bundle. There is no artifact to touch, so a new download can proceed.
    return prior && prior->phase == AppUpdatePhase::kSwapping &&
                   installed >= prior->version
               ? kRefuse
               : kDownload;
  }
  if (!prior || !staged_version || *staged_version != prior->version) {
    return kRefuse;
  }
  // Following a successful exchange, .update holds the previous, older
  // app. A version matching the receipt is therefore still a verified
  // pre-exchange stage. A manual install may already have superseded it.
  // The same version is not enough. The receipt must already be ready and
  // name this offer's URL, size and digest. A preparing receipt is not a
  // verified stage, and a schema 1 receipt cannot name the artifact.
  if (*staged_version > installed && *staged_version == offered &&
      prior->phase == AppUpdatePhase::kReady && offered_artifact &&
      offered_artifact->version == offered &&
      RecordBindsAppUpdateOffer(*prior, *offered_artifact)) {
    return kReuse;
  }
  return kRetire;
}

bool CanClearMovedAppUpdatePreparation(const AppUpdateRecord& prior,
                                       bool prior_path_occupied) {
  return prior.phase == AppUpdatePhase::kPreparing && !prior_path_occupied;
}

bool CommitPreparedAppUpdate(AppUpdateRecord record,
                             const AppUpdateCommitOps& ops) {
  if (record.phase != AppUpdatePhase::kReady) {
    return false;
  }
  record.phase = AppUpdatePhase::kSwapping;
  if (!ops.write(record)) {
    return false;
  }
  if (!ops.exchange()) {
    record.phase = AppUpdatePhase::kReady;
    ops.write(record);
    return false;
  }
  if (ops.park_previous()) {
    record.phase = AppUpdatePhase::kSwapped;
    ops.write(record);
  }
  // The swapping receipt survives either incomplete post-exchange step.
  // Startup can resolve and finalize it using the running bundle's version.
  ops.register_app();
  return true;
}

}  // namespace magican::runtime
