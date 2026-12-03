// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/lifecycle_owner.h"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <utility>

#include "base/containers/span.h"
#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/string_util.h"
#include "base/strings/string_view_util.h"
#include "base/threading/scoped_blocking_call.h"

namespace magican::runtime {
namespace {

// `browser\r\n` is 9 bytes. Anything longer is not the marker.
constexpr size_t kMaxMarkerBytes = 16;

bool OwnershipEnforced(
    int fd,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  struct statfs volume = {};
  return stat_volume(fd, &volume) == 0 &&
         !(volume.f_flags & MNT_IGNORE_OWNERSHIP);
}

bool OwnedAndNotShared(const struct stat& info) {
  return info.st_uid == geteuid() && (info.st_mode & (S_IWGRP | S_IWOTH)) == 0;
}

// `dir` opened as a directory, when it is absolute. Invalid otherwise.
base::ScopedFD OpenAbsoluteDirectory(const base::FilePath& dir) {
  if (dir.empty() || !dir.IsAbsolute()) {
    return base::ScopedFD();
  }
  return base::ScopedFD(HANDLE_EINTR(
      open(dir.value().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
}

// <parent>/run when it is a directory owned by this user without group or
// other write, not reached through a symlink, on a volume that enforces
// ownership. Invalid otherwise.
base::ScopedFD OpenRunIn(
    int parent,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  base::ScopedFD run(HANDLE_EINTR(
      openat(parent, "run", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW)));
  struct stat run_info = {};
  if (!run.is_valid() || fstat(run.get(), &run_info) != 0 ||
      !S_ISDIR(run_info.st_mode) || !OwnedAndNotShared(run_info) ||
      !OwnershipEnforced(run.get(), stat_volume)) {
    return base::ScopedFD();
  }
  return run;
}

// <support>/run, checked as OpenRunIn does.
base::ScopedFD OpenRunDirectory(
    const base::FilePath& support_dir,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  const base::ScopedFD support = OpenAbsoluteDirectory(support_dir);
  if (!support.is_valid()) {
    return base::ScopedFD();
  }
  return OpenRunIn(support.get(), stat_volume);
}

}  // namespace

base::ScopedFD OpenCheckedRunDirectory(
    const base::FilePath& support_dir,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  return OpenRunDirectory(support_dir, stat_volume);
}

bool MarkerNamesBrowser(std::string_view contents) {
  return contents == "browser" || contents == "browser\n" ||
         contents == "browser\r\n";
}

bool BrowserOwnsRuntimeLifecycle(
    const base::FilePath& support_dir,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::ScopedFD run = OpenRunDirectory(support_dir, stat_volume);
  if (!run.is_valid()) {
    return false;
  }
  // O_NONBLOCK: a FIFO planted under the marker name must not hang the read.
  base::ScopedFD marker(
      HANDLE_EINTR(openat(run.get(), kLifecycleOwnerMarker,
                          O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)));
  struct stat info = {};
  if (!marker.is_valid() || fstat(marker.get(), &info) != 0 ||
      !S_ISREG(info.st_mode) || !OwnedAndNotShared(info) || info.st_size <= 0 ||
      info.st_size > static_cast<off_t>(kMaxMarkerBytes) ||
      !OwnershipEnforced(marker.get(), stat_volume)) {
    return false;
  }
  std::array<char, kMaxMarkerBytes + 1> buffer;
  const ssize_t n =
      HANDLE_EINTR(read(marker.get(), buffer.data(), buffer.size()));
  if (n != info.st_size) {
    return false;
  }
  return MarkerNamesBrowser(
      base::as_string_view(base::span(buffer).first(static_cast<size_t>(n))));
}

RunLockResult RunLockResultFor(int flock_result, int flock_errno) {
  if (flock_result == 0) {
    return RunLockResult::kTaken;
  }
  return flock_errno == EWOULDBLOCK ? RunLockResult::kHeldElsewhere
                                    : RunLockResult::kRefused;
}

bool ShouldRelay(bool browser_owns_lifecycle, RunLockResult lock) {
  return browser_owns_lifecycle && lock == RunLockResult::kTaken;
}

namespace {

// <support>/run/<name>, opened with the owner marker's checks and held
// with an exclusive non-blocking flock.
RunLockResult TakeRunLock(
    const base::FilePath& support_dir,
    const char* name,
    base::ScopedFD* lock,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::ScopedFD run = OpenRunDirectory(support_dir, stat_volume);
  if (!run.is_valid()) {
    return RunLockResult::kRefused;
  }
  // O_NONBLOCK: a FIFO planted under the lock's name must not hang the open.
  base::ScopedFD file(HANDLE_EINTR(
      openat(run.get(), name,
             O_RDONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600)));
  struct stat info = {};
  if (!file.is_valid() || fstat(file.get(), &info) != 0 ||
      !S_ISREG(info.st_mode) || !OwnedAndNotShared(info) ||
      !OwnershipEnforced(file.get(), stat_volume)) {
    return RunLockResult::kRefused;
  }
  const int taken = HANDLE_EINTR(flock(file.get(), LOCK_EX | LOCK_NB));
  const RunLockResult result = RunLockResultFor(taken, taken == 0 ? 0 : errno);
  if (result == RunLockResult::kTaken) {
    *lock = std::move(file);
  }
  return result;
}

}  // namespace

RunLockResult TakeHostRelayLock(
    const base::FilePath& support_dir,
    base::ScopedFD* lock,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  return TakeRunLock(support_dir, kHostRelayLock, lock, stat_volume);
}

RunLockResult TakeRuntimeLifecycleLease(
    const base::FilePath& support_dir,
    base::ScopedFD* lease,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  return TakeRunLock(support_dir, kRuntimeLifecycleLease, lease, stat_volume);
}

MutationAdmission DecideMutation(bool browser_owns_lifecycle,
                                 RunLockResult lease) {
  if (!browser_owns_lifecycle) {
    return MutationAdmission::kNotOwner;
  }
  switch (lease) {
    case RunLockResult::kTaken:
      return MutationAdmission::kRun;
    case RunLockResult::kHeldElsewhere:
      return MutationAdmission::kBusy;
    case RunLockResult::kRefused:
      return MutationAdmission::kRefused;
  }
  return MutationAdmission::kRefused;
}

std::string_view MutationRefusalText(MutationAdmission admission) {
  switch (admission) {
    case MutationAdmission::kRun:
      return std::string_view();
    case MutationAdmission::kNotOwner:
      return kNotOwnerText;
    case MutationAdmission::kBusy:
      return kBusyText;
    case MutationAdmission::kRefused:
      return kLeaseRefusedText;
  }
  return kLeaseRefusedText;
}

namespace {

std::optional<std::string> ReadPrivateRunToken(
    const base::FilePath& runtime_root,
    const char* filename,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::ScopedFD root = OpenAbsoluteDirectory(runtime_root);
  if (!root.is_valid() || !OwnershipEnforced(root.get(), stat_volume)) {
    return std::nullopt;
  }
  const base::ScopedFD run = OpenRunIn(root.get(), stat_volume);
  if (!run.is_valid()) {
    return std::nullopt;
  }
  // O_NONBLOCK: a FIFO planted under the token's name must not hang the read.
  base::ScopedFD file(HANDLE_EINTR(openat(
      run.get(), filename, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)));
  struct stat info = {};
  if (!file.is_valid() || fstat(file.get(), &info) != 0 ||
      !S_ISREG(info.st_mode) || info.st_uid != geteuid() ||
      (info.st_mode & 07777) != 0600 ||
      info.st_size != static_cast<off_t>(kHostGatewayTokenLength) ||
      !OwnershipEnforced(file.get(), stat_volume)) {
    return std::nullopt;
  }
  std::array<char, kHostGatewayTokenLength + 1> buffer;
  const ssize_t n =
      HANDLE_EINTR(read(file.get(), buffer.data(), buffer.size()));
  if (n != info.st_size) {
    return std::nullopt;
  }
  std::string token(
      base::as_string_view(base::span(buffer).first(kHostGatewayTokenLength)));
  if (!IsHostGatewayToken(token)) {
    return std::nullopt;
  }
  return token;
}

}  // namespace

std::optional<std::string> ReadHostGatewayToken(
    const base::FilePath& runtime_root,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  return ReadPrivateRunToken(runtime_root, kHostGatewayTokenFile, stat_volume);
}

std::optional<std::string> ReadSetupEnrollmentProof(
    const base::FilePath& runtime_root) {
  return ReadPrivateRunToken(runtime_root, "setup-enrollment.proof", &fstatfs);
}

bool IsHostGatewayToken(std::string_view token) {
  return token.size() == kHostGatewayTokenLength &&
         std::ranges::all_of(token, [](char c) { return base::IsHexDigit(c); });
}

}  // namespace magican::runtime
