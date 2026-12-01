// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/lifecycle_owner.h"

#include <fcntl.h>
#include <stddef.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>

#include "base/containers/span.h"
#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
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

}  // namespace

bool MarkerNamesBrowser(std::string_view contents) {
  return contents == "browser" || contents == "browser\n" ||
         contents == "browser\r\n";
}

bool BrowserOwnsRuntimeLifecycle(
    const base::FilePath& support_dir,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  if (support_dir.empty() || !support_dir.IsAbsolute()) {
    return false;
  }
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  base::ScopedFD support(HANDLE_EINTR(
      open(support_dir.value().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
  if (!support.is_valid()) {
    return false;
  }
  base::ScopedFD run(HANDLE_EINTR(openat(
      support.get(), "run", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW)));
  struct stat run_info = {};
  if (!run.is_valid() || fstat(run.get(), &run_info) != 0 ||
      !S_ISDIR(run_info.st_mode) || !OwnedAndNotShared(run_info) ||
      !OwnershipEnforced(run.get(), stat_volume)) {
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

}  // namespace magican::runtime
