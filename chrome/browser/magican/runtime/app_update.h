// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_APP_UPDATE_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_APP_UPDATE_H_

#include <stddef.h>
#include <stdint.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "base/version.h"
#include "url/gurl.h"

namespace magican::runtime {

inline constexpr size_t kMaxAppUpdateFeedBytes = 16 * 1024;
inline constexpr int64_t kMaxAppUpdateDmgBytes = 8LL * 1024 * 1024 * 1024;
inline constexpr size_t kMaxAppUpdateRecordBytes = 16 * 1024;

struct AppUpdateAsset {
  AppUpdateAsset(base::Version version,
                 GURL url,
                 int64_t size,
                 std::array<uint8_t, 32> sha256);
  AppUpdateAsset(const AppUpdateAsset&);
  AppUpdateAsset(AppUpdateAsset&&);
  AppUpdateAsset& operator=(const AppUpdateAsset&);
  AppUpdateAsset& operator=(AppUpdateAsset&&);
  ~AppUpdateAsset();

  base::Version version;
  GURL url;
  int64_t size;
  std::array<uint8_t, 32> sha256;
};

// The release a page showed on Install or Restart. Apply admits a download
// only when a fresh signed feed still names this version, URL, size and
// digest. A staged app restarts only when this is the staged release.
struct AppUpdateOfferMatch {
  std::string version;
  GURL url;
  int64_t size = 0;
  std::array<uint8_t, 32> sha256{};
};

struct AppUpdateCheckState {
  std::string version;
  std::string error;
  bool feed_checked = false;
  // False when the feed URL, key or feature is not configured. That is a
  // different result from a configured feed with no newer release.
  bool feed_configured = false;
  std::string url;
  // Decimal digits, the asset's exact byte length.
  std::string size;
  // Lowercase hex of the 32-byte digest.
  std::string sha256;
};

bool SameAppUpdateOffer(const AppUpdateAsset& asset,
                        const AppUpdateOfferMatch& expected);

// Refuses the release placeholder before constructing an Ed25519 key.
bool AppUpdateKeyConfigured(base::span<const uint8_t, 32> public_key);
bool IsAppUpdateHttpsUrl(const GURL& url);
bool IsAppUpdateAssetUrl(const GURL& url, const GURL& dmg_base);

// A successful empty result means the signed version is equal or older.
base::expected<std::optional<AppUpdateAsset>, std::string> ReadAppUpdateFeed(
    std::string_view envelope,
    base::span<const uint8_t, 32> public_key,
    const GURL& dmg_base,
    const base::Version& running_version);

struct AppUpdatePreflight {
  bool mac = false;
  bool from_disk_image = false;
  bool translocated = false;
  bool real_bundle_path = false;
  bool read_only_volume = false;
  bool writable_parent = false;
};

// The caller can offer the signed download URL for any refusal here.
std::optional<std::string_view> AppUpdatePreflightRefusal(
    const AppUpdatePreflight& facts);

enum class AppUpdatePhase {
  kPreparing,
  kReady,
  kSwapping,
  kSwapped,
};

struct AppUpdateRecord {
  AppUpdateRecord(AppUpdatePhase phase,
                  base::Version version,
                  base::FilePath bundle);
  AppUpdateRecord(const AppUpdateRecord&);
  AppUpdateRecord(AppUpdateRecord&&);
  AppUpdateRecord& operator=(const AppUpdateRecord&);
  AppUpdateRecord& operator=(AppUpdateRecord&&);
  ~AppUpdateRecord();

  AppUpdatePhase phase;
  base::Version version;
  base::FilePath bundle;
  // Set together by BindAppUpdateArtifact. A schema 1 receipt leaves these
  // empty; that stage is unverifiable and is downloaded again.
  GURL url;
  int64_t size = 0;
  std::array<uint8_t, 32> sha256{};
  bool artifact_bound = false;
};

// Records the admitted DMG on `record`. The receipt version must already be
// that release. A refusal clears any previous binding.
bool BindAppUpdateArtifact(AppUpdateRecord& record,
                           const AppUpdateAsset& asset);

// True when `record` names this exact admitted release.
bool RecordBindsAppUpdateOffer(const AppUpdateRecord& record,
                               const AppUpdateAsset& asset);

// True when both receipts name one admitted release. Phase is not compared.
bool AppUpdateReceiptsBindSameOffer(const AppUpdateRecord& left,
                                    const AppUpdateRecord& right);

base::FilePath AppUpdateRecordPath(const base::FilePath& support);
base::FilePath AppUpdateStagedPath(const base::FilePath& bundle);
base::FilePath AppUpdatePreviousPath(const base::FilePath& bundle);
std::optional<std::string> EncodeAppUpdateRecord(const AppUpdateRecord& record);
std::optional<AppUpdateRecord> DecodeAppUpdateRecord(std::string_view json);

enum class AppUpdateStageAction {
  kDownload,
  kReuse,
  kRetire,
  kRefuse,
};

// The caller has excluded unknown receipts and a .previous artifact. A
// present stage is managed only if its verified version matches the receipt.
// It is reused only when the receipt is ready and `offered_artifact` is
// that receipt's bound release.
// Any other offer, including the same version with a different URL, size or
// digest, retires the stage for a new download.
AppUpdateStageAction DecideAppUpdateStage(
    const AppUpdateRecord* prior,
    const base::Version& installed,
    const base::Version& offered,
    bool stage_exists,
    const std::optional<base::Version>& staged_version,
    const AppUpdateAsset* offered_artifact);

bool CanClearMovedAppUpdatePreparation(const AppUpdateRecord& prior,
                                       bool prior_path_occupied);

// The caller holds the install lease and has verified both bundles. The
// exchange keeps a bootable bundle at the public path across interruption.
struct AppUpdateCommitOps {
  base::FunctionRef<bool(const AppUpdateRecord&)> write;
  base::FunctionRef<bool()> exchange;
  base::FunctionRef<bool()> park_previous;
  base::FunctionRef<void()> register_app;
};

bool CommitPreparedAppUpdate(AppUpdateRecord record,
                             const AppUpdateCommitOps& ops);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_APP_UPDATE_H_
