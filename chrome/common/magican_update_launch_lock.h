// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_COMMON_MAGICAN_UPDATE_LAUNCH_LOCK_H_
#define CHROME_COMMON_MAGICAN_UPDATE_LAUNCH_LOCK_H_

#include <errno.h>
#include <sys/file.h>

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

#endif  // CHROME_COMMON_MAGICAN_UPDATE_LAUNCH_LOCK_H_
