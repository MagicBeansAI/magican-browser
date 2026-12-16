// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/paired_join_journal.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <utility>

#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#include "base/threading/scoped_blocking_call.h"

namespace magican::welcome {
namespace {
constexpr char kJournal[] = "MagicanPairedJoinPending.json";
constexpr char kLock[] = ".MagicanPairedJoinPending.lock";
constexpr size_t kMaxJournalBytes = 64 * 1024;

struct LockedProfile {
  base::ScopedFD directory;
  base::ScopedFD lock;
};

std::optional<LockedProfile> LockProfile(const base::FilePath& profile) {
  if (!profile.IsAbsolute())
    return std::nullopt;
  base::ScopedFD dir(HANDLE_EINTR(open(profile.value().c_str(),
      O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)));
  if (!dir.is_valid())
    return std::nullopt;
  base::ScopedFD lock(HANDLE_EINTR(openat(dir.get(), kLock,
      O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600)));
  struct stat metadata = {};
  if (!lock.is_valid() || fstat(lock.get(), &metadata) != 0 ||
      !S_ISREG(metadata.st_mode) || metadata.st_uid != geteuid() ||
      (metadata.st_mode & 077) != 0 ||
      HANDLE_EINTR(flock(lock.get(), LOCK_EX)) != 0)
    return std::nullopt;
  return LockedProfile{std::move(dir), std::move(lock)};
}

PairedJournalRead ReadLocked(int dir) {
  base::ScopedFD file(HANDLE_EINTR(openat(dir, kJournal,
      O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)));
  if (!file.is_valid())
    return {errno == ENOENT ? PairedJournalState::kAbsent
                            : PairedJournalState::kError, {}};
  struct stat metadata = {};
  if (fstat(file.get(), &metadata) != 0 || !S_ISREG(metadata.st_mode) ||
      metadata.st_uid != geteuid() || (metadata.st_mode & 077) != 0 ||
      metadata.st_size <= 0 ||
      static_cast<uint64_t>(metadata.st_size) > kMaxJournalBytes)
    return {};
  std::string data(static_cast<size_t>(metadata.st_size), '\0');
  size_t offset = 0;
  while (offset < data.size()) {
    const ssize_t n = HANDLE_EINTR(read(file.get(), data.data() + offset,
                                         data.size() - offset));
    if (n <= 0)
      return {};
    offset += static_cast<size_t>(n);
  }
  return {PairedJournalState::kPresent, std::move(data)};
}
}  // namespace

PairedJournalRead ReadPairedJoinJournal(const base::FilePath& profile) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  auto locked = LockProfile(profile);
  return locked ? ReadLocked(locked->directory.get()) : PairedJournalRead{};
}

bool CreatePairedJoinJournal(const base::FilePath& profile,
                             std::string_view record) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (record.empty() || record.size() > kMaxJournalBytes)
    return false;
  auto locked = LockProfile(profile);
  if (!locked)
    return false;
  const int dir = locked->directory.get();
  base::ScopedFD file(HANDLE_EINTR(openat(dir, kJournal,
      O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)));
  if (!file.is_valid())
    return false;
  // On any failure leave the marker in place, even if partial: a future
  // handler must fail closed rather than mistake an uncertain write for none.
  return fchmod(file.get(), 0600) == 0 &&
         base::WriteFileDescriptor(file.get(), record) &&
         HANDLE_EINTR(fsync(file.get())) == 0 &&
         HANDLE_EINTR(fsync(dir)) == 0;
}

bool ClearPairedJoinJournal(const base::FilePath& profile,
                            std::string_view expected) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  auto locked = LockProfile(profile);
  if (!locked)
    return false;
  const int dir = locked->directory.get();
  const auto current = ReadLocked(dir);
  if (current.state != PairedJournalState::kPresent ||
      current.record != expected)
    return false;
  return unlinkat(dir, kJournal, 0) == 0 && HANDLE_EINTR(fsync(dir)) == 0;
}
}  // namespace magican::welcome
