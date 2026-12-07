// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/app_update_mac.h"

#import <Security/Security.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <array>
#include <cstdlib>
#include <tuple>
#include <utility>
#include <vector>

#include "base/apple/bridging.h"
#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/feature_list.h"
#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/logging.h"
#include "base/posix/eintr_wrapper.h"
#include "base/process/process_handle.h"
#include "base/process/process_iterator.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/sys_string_conversions.h"
#include "base/time/time.h"
#include "chrome/browser/magican/desktop_retire/retire_files.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/tool_runner.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_update_launch_lock.h"
#include "components/version_info/version_info.h"
#include "crypto/hash.h"

namespace magican::runtime {
namespace {

constexpr char kRecordError[] = "Could not save the app update record.";
constexpr char kQuarantineAttribute[] = "com.apple.quarantine";
constexpr char kHdiutil[] = "/usr/bin/hdiutil";
constexpr char kRegister[] =
    "/System/Library/Frameworks/CoreServices.framework/Versions/A/Frameworks/"
    "LaunchServices.framework/Versions/A/Support/lsregister";

bool Present(const base::FilePath& path) {
  struct stat info;
  return lstat(path.value().c_str(), &info) == 0 || errno != ENOENT;
}

bool PrivateDirectory(const base::FilePath& path, bool create) {
  if (path.empty() || (create && !base::CreateDirectory(path)) ||
      base::MakeAbsoluteFilePath(path) != path) {
    return false;
  }
  struct stat info;
  return lstat(path.value().c_str(), &info) == 0 && S_ISDIR(info.st_mode) &&
         info.st_uid == geteuid() && (info.st_mode & 0077) == 0;
}

base::ScopedFD TakeUpdateLease(const base::FilePath& receipt, bool create) {
  const base::FilePath folder = receipt.DirName();
  if (!PrivateDirectory(folder, create)) {
    return {};
  }
  base::ScopedFD lock(HANDLE_EINTR(
      open(folder.AppendASCII("browser-update.lock").value().c_str(),
           O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600)));
  struct stat info;
  if (!lock.is_valid() || fstat(lock.get(), &info) != 0 ||
      !S_ISREG(info.st_mode) || info.st_uid != geteuid() ||
      info.st_nlink != 1 || (info.st_mode & 0777) != 0600 ||
      flock(lock.get(), LOCK_EX | LOCK_NB) != 0) {
    return {};
  }
  return lock;
}

base::FilePath ReceiptPath() {
  const auto support = SupportDirectory(HomeDirectory());
  return support.empty() ? base::FilePath() : AppUpdateRecordPath(support);
}

std::optional<AppUpdateRecord> ReadRecord(const base::FilePath& receipt) {
  struct stat info;
  if (lstat(receipt.value().c_str(), &info) != 0 || !S_ISREG(info.st_mode) ||
      info.st_uid != geteuid() || info.st_nlink != 1 ||
      (info.st_mode & 0777) != 0600) {
    return std::nullopt;
  }
  const auto json =
      desktop_retire::ReadSmallRegularFile(receipt, kMaxAppUpdateRecordBytes);
  return json ? DecodeAppUpdateRecord(*json) : std::nullopt;
}

bool WriteRecord(const base::FilePath& receipt, const AppUpdateRecord& record) {
  const auto data = EncodeAppUpdateRecord(record);
  return data && desktop_retire::AtomicReplaceFile(receipt, *data, 0600);
}

std::optional<base::Version> SignedBundleVersion(const base::FilePath& bundle) {
  if (!base::DirectoryExists(bundle) ||
      base::MakeAbsoluteFilePath(bundle) != bundle) {
    return std::nullopt;
  }
  NSURL* url = base::apple::FilePathToNSURL(bundle);
  base::apple::ScopedCFTypeRef<SecRequirementRef> requirement;
  base::apple::ScopedCFTypeRef<SecStaticCodeRef> code;
  if (!url ||
      SecRequirementCreateWithString(
          CFSTR("anchor apple generic and "
                "certificate leaf[subject.OU] = \"5DA85B4AXM\" and "
                "identifier \"ai.magicbeans.magican\""),
          kSecCSDefaultFlags, requirement.InitializeInto()) != errSecSuccess ||
      SecStaticCodeCreateWithPath(base::apple::NSToCFPtrCast(url),
                                  kSecCSDefaultFlags,
                                  code.InitializeInto()) != errSecSuccess ||
      SecStaticCodeCheckValidity(
          code.get(),
          kSecCSCheckAllArchitectures | kSecCSStrictValidate |
              kSecCSCheckNestedCode | kSecCSNoNetworkAccess,
          requirement.get()) != errSecSuccess) {
    return std::nullopt;
  }
  NSDictionary* info = [NSDictionary
      dictionaryWithContentsOfURL:base::apple::FilePathToNSURL(
                                      bundle.AppendASCII("Contents/Info.plist"))
                            error:nullptr];
  NSString* version =
      base::apple::ObjCCast<NSString>(info[@"CFBundleShortVersionString"]);
  if (!version) {
    return std::nullopt;
  }
  std::string text = base::SysNSStringToUTF8(version);
  base::Version parsed(text);
  if (!parsed.IsValid() || parsed.components().size() != 4 ||
      parsed.GetString() != text) {
    return std::nullopt;
  }
  return parsed;
}

AppUpdatePreflight ReadPreflight(const base::FilePath& bundle,
                                 bool from_disk_image) {
  const auto parent = bundle.DirName();
  struct statfs volume;
  return {.mac = true,
          .from_disk_image = from_disk_image,
          .translocated =
              bundle.value().find("/AppTranslocation/") != std::string::npos,
          .real_bundle_path = !bundle.empty() &&
                              base::MakeAbsoluteFilePath(bundle) == bundle &&
                              base::DirectoryExists(bundle),
          .read_only_volume = statfs(parent.value().c_str(), &volume) != 0 ||
                              (volume.f_flags & MNT_RDONLY) != 0,
          .writable_parent = access(parent.value().c_str(), W_OK | X_OK) == 0};
}

bool RemoveStaleDownload(const base::FilePath& path) {
  struct stat info;
  if (lstat(path.value().c_str(), &info) != 0) {
    return errno == ENOENT;
  }
  return S_ISREG(info.st_mode) && info.st_uid == geteuid() &&
         info.st_nlink == 1 && base::DeleteFile(path);
}

bool DownloadMatches(const base::FilePath& path, const AppUpdateAsset& asset) {
  base::ScopedFD fd(HANDLE_EINTR(
      open(path.value().c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC)));
  struct stat info;
  if (!fd.is_valid() || fstat(fd.get(), &info) != 0 || !S_ISREG(info.st_mode) ||
      info.st_uid != geteuid() || info.st_nlink != 1 ||
      info.st_size != asset.size) {
    return false;
  }
  base::File file(std::move(fd));
  std::array<uint8_t, crypto::hash::kSha256Size> digest;
  return crypto::hash::HashFile(crypto::hash::kSha256, &file, digest) &&
         digest == asset.sha256;
}

ToolResult RunLocal(const char* program,
                    const std::vector<std::string>& args,
                    base::TimeDelta timeout) {
  ToolOptions options;
  options.new_process_group = true;
  return RunToolWith(base::FilePath(program), args, timeout, options);
}

bool UnmountImage(const base::FilePath& mount) {
  if (RunLocal(kHdiutil, {"detach", mount.value()}, base::Seconds(15))
          .success()) {
    return true;
  }
  if (RunLocal(kHdiutil, {"detach", "-force", mount.value()}, base::Seconds(15))
          .success()) {
    return true;
  }
  struct statfs volume;
  return statfs(mount.value().c_str(), &volume) == 0 &&
         mount.value() != volume.f_mntonname;
}

bool DetachMount(base::ScopedTempDir& mount) {
  if (UnmountImage(mount.GetPath())) {
    return true;
  }
  // Do not recursively clean up through an image that remains mounted.
  LOG(ERROR) << "Could not detach the Magican update disk image";
  std::ignore = mount.Take();
  return false;
}

std::optional<base::FilePath> FindBundle(const base::FilePath& mount,
                                         const base::FilePath& expected) {
  base::FileEnumerator entries(
      mount, false,
      base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES |
          base::FileEnumerator::SHOW_SYM_LINKS,
      {}, base::FileEnumerator::FolderSearchPolicy::ALL,
      base::FileEnumerator::ErrorPolicy::STOP_ENUMERATION);
  std::optional<base::FilePath> found;
  for (auto path = entries.Next(); !path.empty(); path = entries.Next()) {
    if (!path.MatchesFinalExtension(FILE_PATH_LITERAL(".app"))) {
      continue;
    }
    if (found || path.BaseName() != expected || base::IsLink(path) ||
        !base::DirectoryExists(path)) {
      return std::nullopt;
    }
    found = path;
  }
  return entries.GetError() == base::File::FILE_OK ? found : std::nullopt;
}

bool DropQuarantine(const base::FilePath& bundle) {
  const auto clear = [](const base::FilePath& path) {
    return removexattr(path.value().c_str(), kQuarantineAttribute,
                       XATTR_NOFOLLOW) == 0 ||
           errno == ENOATTR;
  };
  if (!clear(bundle)) {
    return false;
  }
  base::FileEnumerator entries(
      bundle, true,
      base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES |
          base::FileEnumerator::SHOW_SYM_LINKS,
      {}, base::FileEnumerator::FolderSearchPolicy::ALL,
      base::FileEnumerator::ErrorPolicy::STOP_ENUMERATION);
  for (auto path = entries.Next(); !path.empty(); path = entries.Next()) {
    if (!base::IsLink(path) && !clear(path)) {
      return false;
    }
  }
  return entries.GetError() == base::File::FILE_OK;
}

int LaunchLockDescriptor(const base::FilePath& bundle) {
  const char* descriptor = std::getenv(MAGICAN_UPDATE_LAUNCH_LOCK_FD);
  int fd = -1;
  if (!descriptor || !base::StringToInt(descriptor, &fd) || fd < 0) {
    return -1;
  }
  const int flags = fcntl(fd, F_GETFD);
  struct stat locked;
  struct stat parent;
  if (flags < 0 || (flags & FD_CLOEXEC) == 0 ||
      !MagicanIsSearchDescriptor(fd) || fstat(fd, &locked) != 0 ||
      !S_ISDIR(locked.st_mode) ||
      stat(bundle.DirName().value().c_str(), &parent) != 0 ||
      locked.st_dev != parent.st_dev || locked.st_ino != parent.st_ino) {
    return -1;
  }
  return fd;
}

bool AnotherBrowserIsRunning(const base::FilePath& bundle) {
  const auto executable =
      base::GetProcessExecutablePath(base::GetCurrentProcessHandle());
  if (executable.empty() || !bundle.IsParent(executable)) {
    return true;
  }
  const std::string names[] = {executable.BaseName().value(),
                               "Magican Fenced Browser"};
  for (const auto& name : names) {
    base::NamedProcessIterator candidates(name, nullptr);
    while (const auto* entry = candidates.NextProcessEntry()) {
      if (entry->pid() == base::GetCurrentProcId()) {
        continue;
      }
      const auto path = base::GetProcessExecutablePath(entry->pid());
      if (path.empty() || bundle.IsParent(path)) {
        return true;
      }
    }
  }
  return false;
}

bool RenameExclusive(const base::FilePath& source,
                     const base::FilePath& destination) {
  return renamex_np(source.value().c_str(), destination.value().c_str(),
                    RENAME_EXCL) == 0;
}

// The caller has verified this bundle. Remove it from the updater's fixed
// slot atomically before a recursive cleanup that could be interrupted.
bool RetireVerifiedBundle(const base::FilePath& path) {
  base::ScopedTempDir trash;
  return trash.CreateUniqueTempDirUnderPath(path.DirName()) &&
         RenameExclusive(path, trash.GetPath().Append(path.BaseName()));
}

bool ParkPrevious(const AppUpdateRecord& record) {
  const auto old = AppUpdateStagedPath(record.bundle);
  const auto previous = AppUpdatePreviousPath(record.bundle);
  const auto parked_version = SignedBundleVersion(previous);
  if (parked_version && *parked_version < record.version && !Present(old)) {
    return true;
  }
  const auto old_version = SignedBundleVersion(old);
  return old_version && *old_version < record.version &&
         RenameExclusive(old, previous);
}

}  // namespace

AppUpdateInstall::AppUpdateInstall(AppUpdateRecord record,
                                   base::FilePath receipt,
                                   base::ScopedFD lease)
    : record(std::move(record)),
      receipt(std::move(receipt)),
      lease(std::move(lease)) {}
AppUpdateInstall::AppUpdateInstall(AppUpdateInstall&&) = default;
AppUpdateInstall& AppUpdateInstall::operator=(AppUpdateInstall&&) = default;
AppUpdateInstall::~AppUpdateInstall() = default;

AppUpdatePreparation::AppUpdatePreparation() = default;
AppUpdatePreparation::AppUpdatePreparation(AppUpdatePreparation&&) = default;
AppUpdatePreparation& AppUpdatePreparation::operator=(AppUpdatePreparation&&) =
    default;
AppUpdatePreparation::~AppUpdatePreparation() = default;

bool VerifyRunningAppUpdateBundle(const base::FilePath& bundle) {
  return SignedBundleVersion(base::MakeAbsoluteFilePath(bundle)).has_value();
}

AppUpdatePreparation PrepareAppUpdate(const base::FilePath& bundle,
                                      bool from_disk_image,
                                      const AppUpdateAsset& asset) {
  AppUpdatePreparation result;
  if (auto refusal =
          AppUpdatePreflightRefusal(ReadPreflight(bundle, from_disk_image))) {
    result.error = *refusal;
    result.offer_manual_download = true;
    return result;
  }
  if (LaunchLockDescriptor(bundle) < 0) {
    result.error = "This app location does not support coordinated updates.";
    result.offer_manual_download = true;
    return result;
  }
  const auto receipt = ReceiptPath();
  base::ScopedFD lease = TakeUpdateLease(receipt, true);
  if (!lease.is_valid()) {
    result.error = "App update storage is unavailable or already in use.";
    return result;
  }
  const auto current = SignedBundleVersion(bundle);
  if (!current || asset.version <= *current) {
    result.error = "The installed browser changed during the update check.";
    return result;
  }
  auto prior = ReadRecord(receipt);
  if ((Present(receipt) && !prior) || Present(AppUpdatePreviousPath(bundle))) {
    result.error = "A previous app update needs to finish before installing.";
    return result;
  }
  if (prior && prior->bundle != bundle) {
    const auto& old_bundle = prior->bundle;
    if (!CanClearMovedAppUpdatePreparation(
            *prior, Present(old_bundle) ||
                        Present(AppUpdateStagedPath(old_bundle)) ||
                        Present(AppUpdatePreviousPath(old_bundle))) ||
        !base::DeleteFile(receipt)) {
      result.error = "A previous app update belongs to another installation.";
      return result;
    }
    prior.reset();
  }
  const auto staged = AppUpdateStagedPath(bundle);
  const bool stage_exists = Present(staged);
  const auto version =
      stage_exists ? SignedBundleVersion(staged) : std::nullopt;
  const auto action =
      DecideAppUpdateStage(prior ? &*prior : nullptr, *current, asset.version,
                           stage_exists, version, &asset);
  if (action == AppUpdateStageAction::kRefuse) {
    result.error = "The existing app update could not be reconciled.";
    return result;
  }
  if (action == AppUpdateStageAction::kReuse) {
    // Keep the receipt's binding. Stamping the current feed onto this
    // bundle would accept a republished artifact that was never downloaded.
    if (!prior || !RecordBindsAppUpdateOffer(*prior, asset)) {
      result.error = "The existing app update could not be reconciled.";
      return result;
    }
    AppUpdateRecord ready = *prior;
    ready.phase = AppUpdatePhase::kReady;
    if (!DropQuarantine(staged) || !WriteRecord(receipt, ready)) {
      result.error = "Could not prepare the verified staged app update.";
      return result;
    }
    result.install.emplace(std::move(ready), receipt, std::move(lease));
    return result;
  }
  if (action == AppUpdateStageAction::kRetire &&
      !RetireVerifiedBundle(staged)) {
    result.error = "Could not clear the previous staged app update.";
    return result;
  }
  base::FilePath cache;
  if (!base::apple::GetUserDirectory(NSCachesDirectory, &cache)) {
    result.error = "Could not find the app update cache.";
    return result;
  }
  cache = cache.AppendASCII("MagicanBrowserUpdate");
  if (!PrivateDirectory(cache, true)) {
    result.error = "Could not prepare the private app update cache.";
    return result;
  }
  // Only download files live at this level. The mount directories are
  // separate and must never be recursed by this sweep.
  base::FileEnumerator stale(
      cache, false,
      base::FileEnumerator::FILES | base::FileEnumerator::SHOW_SYM_LINKS);
  stale.ForEach([](const base::FilePath& path) { RemoveStaleDownload(path); });
  AppUpdateRecord preparing(AppUpdatePhase::kPreparing, asset.version, bundle);
  if (!BindAppUpdateArtifact(preparing, asset) ||
      !WriteRecord(receipt, preparing)) {
    result.error = kRecordError;
    return result;
  }
  base::FilePath download;
  // Each attempt has a different path. Cancelling a SimpleURLLoader can
  // asynchronously unlink its old file after the lease is released.
  if (!base::CreateTemporaryFileInDir(cache, &download)) {
    result.error = "Could not create a private app update download.";
    return result;
  }
  result.install.emplace(std::move(preparing), receipt, std::move(lease));
  result.install->download = download;
  return result;
}

base::expected<AppUpdateInstall, std::string> StageDownloadedAppUpdate(
    AppUpdateInstall install,
    const AppUpdateAsset& asset) {
  base::ScopedClosureRunner remove_image(
      base::BindOnce([](base::FilePath path) { RemoveStaleDownload(path); },
                     install.download));
  if (!RecordBindsAppUpdateOffer(install.record, asset) ||
      !DownloadMatches(install.download, asset)) {
    return base::unexpected(
        "The downloaded app update did not match the feed.");
  }
  base::ScopedTempDir mount;
  base::ScopedTempDir scratch;
  if (!mount.CreateUniqueTempDirUnderPath(install.download.DirName()) ||
      !scratch.CreateUniqueTempDirUnderPath(install.record.bundle.DirName())) {
    return base::unexpected(
        "Could not prepare the app update staging folders.");
  }
  base::ScopedClosureRunner unmount(base::BindOnce(
      [](base::ScopedTempDir* mount) { DetachMount(*mount); }, &mount));
  if (!RunLocal(
           kHdiutil,
           {"attach", "-nobrowse", "-readonly", "-noautoopen", "-mountpoint",
            mount.GetPath().value(), install.download.value()},
           base::Seconds(90))
           .success()) {
    return base::unexpected("Could not mount the downloaded app update.");
  }
  const auto name = install.record.bundle.BaseName();
  const auto source = FindBundle(mount.GetPath(), name);
  const auto copy = scratch.GetPath().Append(name);
  if (!source || !RunLocal("/usr/bin/ditto", {source->value(), copy.value()},
                           base::Minutes(3))
                      .success()) {
    return base::unexpected(
        "Could not copy the expected app from the disk image.");
  }
  std::ignore = unmount.Release();
  if (!DetachMount(mount)) {
    return base::unexpected("Could not detach the downloaded app update.");
  }
  if (SignedBundleVersion(copy) != asset.version || !DropQuarantine(copy)) {
    return base::unexpected(
        "The staged browser did not pass signature verification.");
  }
  const auto destination = AppUpdateStagedPath(install.record.bundle);
  if (!RenameExclusive(copy, destination)) {
    return base::unexpected("Could not place the verified app beside Magican.");
  }
  install.record.phase = AppUpdatePhase::kReady;
  if (!WriteRecord(install.receipt, install.record)) {
    return base::unexpected(kRecordError);
  }
  install.download.clear();
  return install;
}

void SwapAppUpdateAtExit(AppUpdateInstall install) {
  // PostDestroyThreads runs after BrowserMainLoop allows blocking and waits
  // on the main thread and after it shuts down the ThreadPool.
  if (!base::FeatureList::IsEnabled(chrome::features::kMagicanSelfUpdate)) {
    return;
  }
  const auto& bundle = install.record.bundle;
  const auto staged = AppUpdateStagedPath(bundle);
  const auto previous = AppUpdatePreviousPath(bundle);
  const auto prior = ReadRecord(install.receipt);
  const auto old_version = SignedBundleVersion(bundle);
  if (!prior || prior->phase != AppUpdatePhase::kReady ||
      prior->version != install.record.version || prior->bundle != bundle ||
      !AppUpdateReceiptsBindSameOffer(*prior, install.record) ||
      old_version != version_info::GetVersion() ||
      *old_version >= install.record.version ||
      SignedBundleVersion(staged) != install.record.version ||
      AppUpdatePreflightRefusal(ReadPreflight(bundle, false)) ||
      Present(previous)) {
    LOG(WARNING) << "Magican app update remains staged";
    return;
  }
  // Upgrade the descriptor owned by this launcher. It remains exclusive
  // until process exit, including the receipt write and exchange. A new
  // launch can enter its thin launcher but cannot load the framework yet.
  const int launch_lock = LaunchLockDescriptor(bundle);
  if (launch_lock < 0 ||
      MagicanUpdateFlock(launch_lock, LOCK_EX | LOCK_NB) != 0 ||
      AnotherBrowserIsRunning(bundle)) {
    LOG(WARNING) << "Magican app update remains staged";
    return;
  }
  const bool swapped = CommitPreparedAppUpdate(
      install.record,
      {.write =
           [&](const AppUpdateRecord& record) {
             return WriteRecord(install.receipt, record);
           },
       .exchange =
           [&] {
             return renamex_np(staged.value().c_str(), bundle.value().c_str(),
                               RENAME_SWAP) == 0;
           },
       .park_previous = [&] { return ParkPrevious(install.record); },
       .register_app =
           [&] {
             if (!RunLocal(kRegister, {"-f", bundle.value()}, base::Seconds(15))
                      .success()) {
               LOG(WARNING)
                   << "Could not register the updated Magican application";
             }
           }});
  if (!swapped) {
    LOG(ERROR) << "Could not exchange the staged Magican update";
  }
}

void FinalizeAppUpdate(const base::FilePath& bundle,
                       const base::Version& running_version) {
  const auto receipt = ReceiptPath();
  if (!Present(receipt)) {
    return;
  }
  auto lease = TakeUpdateLease(receipt, false);
  if (!lease.is_valid()) {
    return;
  }
  auto record = ReadRecord(receipt);
  if (!record || record->bundle != bundle ||
      record->version != running_version ||
      (record->phase != AppUpdatePhase::kSwapping &&
       record->phase != AppUpdatePhase::kSwapped) ||
      SignedBundleVersion(bundle) != running_version) {
    return;
  }
  if (record->phase == AppUpdatePhase::kSwapping) {
    if (!ParkPrevious(*record)) {
      return;
    }
    record->phase = AppUpdatePhase::kSwapped;
    if (!WriteRecord(receipt, *record)) {
      return;
    }
  }
  const auto backup = AppUpdatePreviousPath(bundle);
  if (Present(backup)) {
    const auto version = SignedBundleVersion(backup);
    if (!version || *version >= running_version ||
        !RetireVerifiedBundle(backup)) {
      return;
    }
  }
  base::DeleteFile(receipt);
}

}  // namespace magican::runtime
