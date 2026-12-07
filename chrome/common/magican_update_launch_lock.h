// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_COMMON_MAGICAN_UPDATE_LAUNCH_LOCK_H_
#define CHROME_COMMON_MAGICAN_UPDATE_LAUNCH_LOCK_H_

#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

// The minimal macOS C launcher owns this close-on-exec descriptor until
// exit. It points to the outer app's parent directory, whose inode survives
// the bundle exchange. All profiles and both browser launchers use it.
#define MAGICAN_UPDATE_LAUNCH_LOCK_FD "MAGICAN_UPDATE_LAUNCH_LOCK_FD"

static inline int MagicanUpdateFlock(int fd, int operation) {
  int result;
  do {
    result = flock(fd, operation);
  } while (result < 0 && errno == EINTR);
  return result;
}

// Search permission suffices for both pathname launch and the lock,
// including accounts that cannot list the shared parent directory.
static inline int MagicanIsSearchDescriptor(int fd) {
  const int flags = fcntl(fd, F_GETFL);
  return flags >= 0 && (flags & O_EXEC) != 0;
}

static inline int MagicanAcquireLaunchLock(const char* parent) {
  int fd;
  do {
    fd = open(*parent ? parent : "/", O_SEARCH | O_CLOEXEC);
  } while (fd < 0 && errno == EINTR);
  if (fd >= 0 &&
      (!MagicanIsSearchDescriptor(fd) || MagicanUpdateFlock(fd, LOCK_SH) != 0)) {
    close(fd);
    return -1;
  }
  return fd;
}

#endif  // CHROME_COMMON_MAGICAN_UPDATE_LAUNCH_LOCK_H_
