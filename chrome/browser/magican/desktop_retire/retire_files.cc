// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/desktop_retire/retire_files.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "base/strings/string_view_util.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/uuid.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"
#include "chrome/browser/magican/common/private_run_dir.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"

namespace magican::desktop_retire {
namespace {

// Larger than any marker, plist or record this module writes.
constexpr size_t kMarkerLimit = 64;
constexpr size_t kAppsMarkerLimit = 16;
constexpr size_t kPlistLimit = 1024 * 1024;

constexpr char kHostGatewayMarker[] = "host-gateway.owner";
constexpr char kEdgeClientMarker[] = "edge-client.owner";

std::string TemporaryName(std::string_view leaf) {
  return base::StrCat({".", leaf, ".",
                       base::Uuid::GenerateRandomV4().AsLowercaseString(),
                       ".tmp"});
}

// Temporary file, fsync, rename and folder fsync, all relative to `dir`.
bool ReplaceAt(int dir, const std::string& leaf, std::string_view contents) {
  const std::string temporary = TemporaryName(leaf);
  base::ScopedFD file(HANDLE_EINTR(
      openat(dir, temporary.c_str(),
             O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)));
  if (!file.is_valid()) {
    return false;
  }
  const bool written = fchmod(file.get(), 0600) == 0 &&
                       base::WriteFileDescriptor(file.get(), contents) &&
                       HANDLE_EINTR(fsync(file.get())) == 0;
  file.reset();
  if (!written ||
      HANDLE_EINTR(renameat(dir, temporary.c_str(), dir, leaf.c_str())) != 0) {
    unlinkat(dir, temporary.c_str(), 0);
    return false;
  }
  return HANDLE_EINTR(fsync(dir)) == 0;
}

bool IsRunMarker(OwnerMarker marker) {
  return marker != OwnerMarker::kAppsOwner;
}

// Writes or (with nullopt) unlinks the marker at `path`. Run markers live at
// the private runtime directory. The Apps marker stays in the durable
// Apps store.
bool SetMarkerFile(OwnerMarker marker,
                   const base::FilePath& path,
                   const std::optional<std::string_view>& contents) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (path.empty() || !path.IsAbsolute()) {
    return false;
  }
  const base::FilePath folder = path.DirName();
  const base::FilePath parent = folder.DirName();
  const std::string leaf = path.BaseName().value();
  if (IsRunMarker(marker)) {
    const auto run = OpenPrivateRunDirectory(
        folder, contents ? RunDirMode::kCreate : RunDirMode::kExisting);
    if (!run.has_value()) {
      return !contents && run.error() == RunDirError::kMissing;
    }
    if (!contents) {
      return unlinkat(run->get(), leaf.c_str(), 0) == 0 || errno == ENOENT;
    }
    return ReplaceAt(run->get(), leaf, *contents);
  }
  if (folder.BaseName().value() != apps_owner::kOwnerDirectory ||
      leaf != apps_owner::kOwnerMarker || !base::CreateDirectory(parent)) {
    return false;
  }
  auto app_data = apps_owner::StateDirectory::OpenAppData(parent);
  if (!app_data.has_value()) {
    return false;
  }
  auto owners = app_data->OpenPrivateChild(apps_owner::kOwnerDirectory,
                                           /*create=*/true);
  if (!owners.has_value()) {
    return false;
  }
  // The Apps store has no unlink. Desktop reads `desktop` as it reads a
  // missing marker (apps_owner_replay.rs), so that is what "absent"
  // restores.
  const std::string_view bytes = contents ? *contents : "desktop\n";
  return owners->Replace(apps_owner::kOwnerMarker, bytes, kAppsMarkerLimit)
      .has_value();
}

// `path` is a real folder: lstat, so a symlink is not.
bool IsRealDirectory(const base::FilePath& path) {
  struct stat info = {};
  return lstat(path.value().c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

}  // namespace

base::FilePath RetirementDirectory(const base::FilePath& support) {
  return support.empty() ? support : support.AppendASCII(kRetirementDirectory);
}

base::FilePath RecordPath(const base::FilePath& support) {
  return support.empty()
             ? support
             : RetirementDirectory(support).AppendASCII(kRecordFile);
}

base::FilePath BackupDirectory(const base::FilePath& support) {
  return support.empty()
             ? support
             : RetirementDirectory(support).AppendASCII(kBackupDirectory);
}

base::FilePath LoginItemPlistPath(const base::FilePath& home) {
  return home.empty() ? home
                      : home.AppendASCII("Library")
                            .AppendASCII("LaunchAgents")
                            .AppendASCII(kLoginItemPlistName);
}

base::FilePath LegacyAgentPlistPath(const base::FilePath& home) {
  return home.empty() ? home
                      : home.AppendASCII("Library")
                            .AppendASCII("LaunchAgents")
                            .AppendASCII(kLegacyAgentPlistName);
}

base::FilePath DesktopAppDataDirectory(const base::FilePath& home) {
  return home.empty() ? home
                      : home.AppendASCII("Library")
                            .AppendASCII("Application Support")
                            .AppendASCII(kDesktopBundleId);
}

base::FilePath OwnerMarkerPath(OwnerMarker marker,
                               const base::FilePath& run,
                               const base::FilePath& root,
                               const base::FilePath& app_data) {
  switch (marker) {
    case OwnerMarker::kRuntimeLifecycle:
      return !run.empty() ? run.AppendASCII(runtime::kLifecycleOwnerMarker)
                          : base::FilePath();
    case OwnerMarker::kHostGateway: {
      const auto leaf = ScopedRuntimeOwnerMarker(root, kHostGatewayMarker);
      return run.empty() || leaf.empty() ? base::FilePath()
                                         : run.AppendASCII(leaf);
    }
    case OwnerMarker::kEdgeClient: {
      const auto leaf = ScopedRuntimeOwnerMarker(root, kEdgeClientMarker);
      return run.empty() || leaf.empty() ? base::FilePath()
                                         : run.AppendASCII(leaf);
    }
    case OwnerMarker::kAppsOwner:
      return app_data.empty()
                 ? app_data
                 : app_data.AppendASCII(apps_owner::kOwnerDirectory)
                       .AppendASCII(apps_owner::kOwnerMarker);
  }
  return {};
}

void MigrateLegacyOwnerMarker(OwnerMarker marker,
                              const base::FilePath& legacy_parent,
                              const base::FilePath& run) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (!IsRunMarker(marker) || !legacy_parent.IsAbsolute() ||
      !run.IsAbsolute()) {
    return;
  }
  const auto target = OwnerMarkerPath(marker, run, legacy_parent, {});
  if (target.empty()) {
    return;
  }
  const auto directory = OpenPrivateRunDirectory(run, RunDirMode::kCreate);
  if (!directory.has_value()) {
    return;
  }
  const std::string leaf = target.BaseName().value();
  const char* legacy_leaf =
      marker == OwnerMarker::kHostGateway  ? kHostGatewayMarker
      : marker == OwnerMarker::kEdgeClient ? kEdgeClientMarker
                                           : runtime::kLifecycleOwnerMarker;
  struct stat info = {};
  if (fstatat(directory->get(), leaf.c_str(), &info, AT_SYMLINK_NOFOLLOW) ==
          0 ||
      errno != ENOENT) {
    return;
  }
  const base::ScopedFD parent(
      HANDLE_EINTR(open(legacy_parent.value().c_str(),
                        O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW)));
  const auto owned_volume = [](int fd) {
    struct statfs volume = {};
    return fstatfs(fd, &volume) == 0 && (volume.f_flags & MNT_LOCAL) &&
           !(volume.f_flags & MNT_IGNORE_OWNERSHIP);
  };
  if (!parent.is_valid() || !owned_volume(parent.get())) {
    return;
  }
  const base::ScopedFD old_run(HANDLE_EINTR(openat(
      parent.get(), "run", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW)));
  if (!old_run.is_valid() || fstat(old_run.get(), &info) != 0 ||
      info.st_uid != geteuid() || (info.st_mode & 0022) ||
      !owned_volume(old_run.get())) {
    return;
  }
  const base::ScopedFD source(
      HANDLE_EINTR(openat(old_run.get(), legacy_leaf,
                          O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)));
  if (!source.is_valid() || fstat(source.get(), &info) != 0 ||
      !S_ISREG(info.st_mode) || info.st_uid != geteuid() ||
      (info.st_mode & 0022) || info.st_size < 7 || info.st_size > 9 ||
      !owned_volume(source.get())) {
    return;
  }
  std::array<char, 10> bytes;
  const ssize_t count =
      HANDLE_EINTR(read(source.get(), bytes.data(), bytes.size()));
  if (count != info.st_size ||
      !runtime::MarkerNamesBrowser(base::as_string_view(
          base::span(bytes).first(static_cast<size_t>(count))))) {
    return;
  }

  struct stat current = {};
  if (fstatat(old_run.get(), legacy_leaf, &current, AT_SYMLINK_NOFOLLOW) != 0 ||
      current.st_dev != info.st_dev || current.st_ino != info.st_ino ||
      current.st_mode != info.st_mode || current.st_uid != info.st_uid) {
    return;
  }

  // Publish at most once and keep the legacy marker for the matched rollback.
  // A concurrently written new marker is authoritative.
  const auto temporary = TemporaryName(leaf);
  const base::ScopedFD file(HANDLE_EINTR(
      openat(directory->get(), temporary.c_str(),
             O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600)));
  if (!file.is_valid()) {
    return;
  }
  if (fchmod(file.get(), 0600) == 0 &&
      base::WriteFileDescriptor(file.get(), kBrowserMarkerContents) &&
      HANDLE_EINTR(fsync(file.get())) == 0 &&
      HANDLE_EINTR(linkat(directory->get(), temporary.c_str(), directory->get(),
                          leaf.c_str(), 0)) == 0) {
    HANDLE_EINTR(fsync(directory->get()));
  }
  unlinkat(directory->get(), temporary.c_str(), 0);
}

std::optional<std::string> ReadSmallRegularFile(const base::FilePath& path,
                                                size_t limit) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (path.empty()) {
    return std::nullopt;
  }
  // O_NONBLOCK: a FIFO planted at the path must not hang the read.
  base::ScopedFD fd(HANDLE_EINTR(open(
      path.value().c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)));
  struct stat info = {};
  if (!fd.is_valid() || fstat(fd.get(), &info) != 0 || !S_ISREG(info.st_mode) ||
      info.st_size < 0 || static_cast<size_t>(info.st_size) > limit) {
    return std::nullopt;
  }
  std::string contents(static_cast<size_t>(info.st_size), '\0');
  size_t offset = 0;
  while (offset < contents.size()) {
    auto remaining = base::as_writable_byte_span(contents).subspan(offset);
    const ssize_t n =
        HANDLE_EINTR(read(fd.get(), remaining.data(), remaining.size()));
    if (n <= 0) {
      return std::nullopt;
    }
    offset += static_cast<size_t>(n);
  }
  return contents;
}

std::optional<RetireRecord> ReadRecord(const base::FilePath& support) {
  const std::optional<std::string> text =
      ReadSmallRegularFile(RecordPath(support), kPlistLimit);
  if (!text) {
    return std::nullopt;
  }
  return ParseRecord(*text);
}

bool WriteRecord(const base::FilePath& support, const RetireRecord& record) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (support.empty() || !base::CreateDirectory(RetirementDirectory(support))) {
    return false;
  }
  return AtomicReplaceFile(RecordPath(support), SerializeRecord(record), 0600);
}

bool AtomicReplaceFile(const base::FilePath& path,
                       std::string_view contents,
                       int mode) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (path.empty() || !path.IsAbsolute()) {
    return false;
  }
  base::ScopedFD dir(HANDLE_EINTR(open(path.DirName().value().c_str(),
                                       O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
  if (!dir.is_valid()) {
    return false;
  }
  const std::string leaf = path.BaseName().value();
  const std::string temporary = TemporaryName(leaf);
  base::ScopedFD file(HANDLE_EINTR(
      openat(dir.get(), temporary.c_str(),
             O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)));
  if (!file.is_valid()) {
    return false;
  }
  const bool written = fchmod(file.get(), static_cast<mode_t>(mode)) == 0 &&
                       base::WriteFileDescriptor(file.get(), contents) &&
                       HANDLE_EINTR(fsync(file.get())) == 0;
  file.reset();
  if (!written || HANDLE_EINTR(renameat(dir.get(), temporary.c_str(), dir.get(),
                                        leaf.c_str())) != 0) {
    unlinkat(dir.get(), temporary.c_str(), 0);
    return false;
  }
  // The rename is what matters; a failed folder fsync only weakens it.
  [[maybe_unused]] const int synced = HANDLE_EINTR(fsync(dir.get()));
  return true;
}

std::optional<base::FilePath> BackupPathFor(const base::FilePath& file,
                                            const base::FilePath& backup_dir) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (backup_dir.empty() || !base::CreateDirectory(backup_dir)) {
    return std::nullopt;
  }
  return backup_dir.AppendASCII(
      base::StrCat({file.BaseName().value(), ".",
                    base::Uuid::GenerateRandomV4().AsLowercaseString()}));
}

bool MoveFileTo(const base::FilePath& file, const base::FilePath& destination) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (rename(file.value().c_str(), destination.value().c_str()) == 0) {
    return true;
  }
  if (errno != EXDEV || !base::CopyFile(file, destination)) {
    return false;
  }
  if (!base::DeleteFile(file)) {
    base::DeleteFile(destination);
    return false;
  }
  return true;
}

bool CopyFileTo(const base::FilePath& file, const base::FilePath& destination) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  // Temporary file, fsync and rename: a crash never leaves a truncated
  // backup that a rollback would write over the original (Fable r2 note).
  const std::optional<std::string> contents =
      ReadSmallRegularFile(file, kPlistLimit);
  return contents && AtomicReplaceFile(destination, *contents, 0600);
}

std::optional<base::FilePath> ResolvedRemovableBundle(
    const base::FilePath& bundle,
    const base::FilePath& home) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (!bundle.IsAbsolute() || !IsRemovableLocation(bundle, home) ||
      !IsRealDirectory(bundle)) {
    return std::nullopt;
  }
  const base::FilePath real = base::MakeAbsoluteFilePath(bundle);
  const base::FilePath real_home =
      home.empty() ? home : base::MakeAbsoluteFilePath(home);
  if (real.empty() || real.Extension() != ".app" ||
      IsIgnoredLocation(real, real_home)) {
    return std::nullopt;
  }
  // An Applications folder counts only when it is itself a real folder: a
  // symlinked one points somewhere this check cannot vouch for, such as
  // another volume or a build output.
  std::vector<base::FilePath> roots = {base::FilePath("/Applications")};
  if (!home.empty()) {
    roots.push_back(home.AppendASCII("Applications"));
  }
  for (const base::FilePath& root : roots) {
    if (!IsRealDirectory(root)) {
      continue;
    }
    const base::FilePath real_root = base::MakeAbsoluteFilePath(root);
    if (!real_root.empty() && real_root.IsParent(real)) {
      return real;
    }
  }
  return std::nullopt;
}

bool OnReadOnlyVolume(const base::FilePath& path) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  struct statfs volume = {};
  return statfs(path.value().c_str(), &volume) == 0 &&
         (volume.f_flags & MNT_RDONLY);
}

MarkerState ReadOwnerMarker(OwnerMarker marker,
                            const base::FilePath& run,
                            const base::FilePath& root,
                            const base::FilePath& app_data) {
  MarkerState state;
  state.marker = marker;
  state.path = OwnerMarkerPath(marker, run, root, app_data);
  if (state.path.empty()) {
    return state;
  }
  switch (marker) {
    case OwnerMarker::kRuntimeLifecycle:
    case OwnerMarker::kAppsOwner:
      // Created on write.
      state.location_available = true;
      break;
    case OwnerMarker::kHostGateway:
    case OwnerMarker::kEdgeClient:
      // Setup creates the runtime root; retirement never does.
      state.location_available = base::DirectoryExists(root);
      break;
  }
  if (IsRunMarker(marker) &&
      !OpenPrivateRunDirectory(state.path.DirName()).has_value()) {
    return state;
  }
  state.contents = ReadSmallRegularFile(state.path, kMarkerLimit);
  return state;
}

bool WriteOwnerMarker(OwnerMarker marker,
                      std::string_view contents,
                      const base::FilePath& run,
                      const base::FilePath& root,
                      const base::FilePath& app_data) {
  if (contents.empty()) {
    return false;
  }
  return SetMarkerFile(marker, OwnerMarkerPath(marker, run, root, app_data),
                       std::optional<std::string_view>(contents));
}

bool WriteQuitMarker(const base::FilePath& marker, std::string_view contents) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (marker.empty() || !marker.IsAbsolute() ||
      !base::CreateDirectory(marker.DirName())) {
    return false;
  }
  return base::WriteFile(marker, contents);
}

}  // namespace magican::desktop_retire
