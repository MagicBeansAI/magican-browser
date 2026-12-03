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
#include "base/threading/scoped_blocking_call.h"
#include "base/uuid.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"

namespace magican::desktop_retire {
namespace {

// Larger than any marker, plist or record this module writes.
constexpr size_t kMarkerLimit = 64;
constexpr size_t kAppsMarkerLimit = 16;
constexpr size_t kPlistLimit = 1024 * 1024;

constexpr char kRunDirectory[] = "run";
constexpr char kHostGatewayMarker[] = "host-gateway.owner";
constexpr char kEdgeClientMarker[] = "edge-client.owner";

bool OwnershipEnforced(int fd) {
  struct statfs volume = {};
  return fstatfs(fd, &volume) == 0 && !(volume.f_flags & MNT_IGNORE_OWNERSHIP);
}

// `parent`, followed if it is a link (the host gateway's reader follows the
// runtime root too), then its run/ child, created 0700 when `create`. The
// run/ folder must be a real folder owned by this user, not group or other
// writable, on a volume that enforces ownership: what every marker reader
// checks (lifecycle_owner.cc, edge_host.cc).
base::ScopedFD OpenRunDirectory(const base::FilePath& parent, bool create) {
  base::ScopedFD parent_fd(HANDLE_EINTR(
      open(parent.value().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
  if (!parent_fd.is_valid() || !OwnershipEnforced(parent_fd.get())) {
    return {};
  }
  if (create &&
      HANDLE_EINTR(mkdirat(parent_fd.get(), kRunDirectory, 0700)) != 0 &&
      errno != EEXIST) {
    return {};
  }
  base::ScopedFD run(
      HANDLE_EINTR(openat(parent_fd.get(), kRunDirectory,
                          O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)));
  struct stat info = {};
  if (!run.is_valid() || fstat(run.get(), &info) != 0 ||
      !S_ISDIR(info.st_mode) || info.st_uid != geteuid() ||
      (info.st_mode & 0022) || !OwnershipEnforced(run.get())) {
    return {};
  }
  return run;
}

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
// <parent>/run/<leaf>; `create_parent` creates <parent> first (the support
// folder), never a runtime root. The Apps marker lives at
// <app data>/app-owners/active-owner and goes through the Apps store.
bool SetMarkerFile(OwnerMarker marker,
                   const base::FilePath& path,
                   const std::optional<std::string_view>& contents,
                   bool create_parent) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (path.empty() || !path.IsAbsolute()) {
    return false;
  }
  const base::FilePath folder = path.DirName();
  const base::FilePath parent = folder.DirName();
  const std::string leaf = path.BaseName().value();
  if (IsRunMarker(marker)) {
    if (folder.BaseName().value() != kRunDirectory) {
      return false;
    }
    if (create_parent && !base::CreateDirectory(parent)) {
      return false;
    }
    const base::ScopedFD run = OpenRunDirectory(parent, contents.has_value());
    if (!run.is_valid()) {
      return !contents.has_value() && !base::DirectoryExists(folder);
    }
    if (!contents) {
      return unlinkat(run.get(), leaf.c_str(), 0) == 0 || errno == ENOENT;
    }
    return ReplaceAt(run.get(), leaf, *contents);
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
                               const base::FilePath& support,
                               const base::FilePath& root,
                               const base::FilePath& app_data) {
  switch (marker) {
    case OwnerMarker::kRuntimeLifecycle:
      return support.empty() ? support
                             : support.AppendASCII(kRunDirectory)
                                   .AppendASCII(runtime::kLifecycleOwnerMarker);
    case OwnerMarker::kHostGateway:
      return root.empty() ? root
                          : root.AppendASCII(kRunDirectory)
                                .AppendASCII(kHostGatewayMarker);
    case OwnerMarker::kEdgeClient:
      return root.empty() ? root
                          : root.AppendASCII(kRunDirectory)
                                .AppendASCII(kEdgeClientMarker);
    case OwnerMarker::kAppsOwner:
      return app_data.empty()
                 ? app_data
                 : app_data.AppendASCII(apps_owner::kOwnerDirectory)
                       .AppendASCII(apps_owner::kOwnerMarker);
  }
  return {};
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

bool RestoreFromBackup(const MovedPlist& moved, bool overwrite) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const std::optional<std::string> contents =
      ReadSmallRegularFile(moved.backup, kPlistLimit);
  if (!contents) {
    return false;
  }
  struct stat existing = {};
  if (!overwrite && lstat(moved.original.value().c_str(), &existing) == 0) {
    return false;
  }
  if (!base::CreateDirectory(moved.original.DirName())) {
    return false;
  }
  return AtomicReplaceFile(moved.original, *contents, 0644);
}

MarkerState ReadOwnerMarker(OwnerMarker marker,
                            const base::FilePath& support,
                            const base::FilePath& root,
                            const base::FilePath& app_data) {
  MarkerState state;
  state.marker = marker;
  state.path = OwnerMarkerPath(marker, support, root, app_data);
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
  state.contents = ReadSmallRegularFile(state.path, kMarkerLimit);
  return state;
}

bool WriteOwnerMarker(OwnerMarker marker,
                      std::string_view contents,
                      const base::FilePath& support,
                      const base::FilePath& root,
                      const base::FilePath& app_data) {
  if (contents.empty()) {
    return false;
  }
  return SetMarkerFile(
      marker, OwnerMarkerPath(marker, support, root, app_data),
      std::optional<std::string_view>(contents),
      /*create_parent=*/marker == OwnerMarker::kRuntimeLifecycle);
}

bool RestoreOwnerMarker(const MarkerPrior& prior) {
  if (prior.contents && prior.contents->empty()) {
    // An empty marker cannot be written through the Apps store; for a run
    // marker it reads as absent anyway.
    return SetMarkerFile(prior.marker, prior.path, std::nullopt,
                         /*create_parent=*/false);
  }
  return SetMarkerFile(prior.marker, prior.path,
                       prior.contents
                           ? std::optional<std::string_view>(*prior.contents)
                           : std::nullopt,
                       /*create_parent=*/false);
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
