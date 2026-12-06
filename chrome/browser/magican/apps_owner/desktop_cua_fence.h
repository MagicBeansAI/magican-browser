// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_DESKTOP_CUA_FENCE_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_DESKTOP_CUA_FENCE_H_

#include <stdint.h>
#include <sys/types.h>

#include <optional>
#include <string>

#include "base/files/file_path.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"

namespace magican::apps_owner {

struct CuaDaemonGeneration {
  base::FilePath socket;
  pid_t pid;
  uint64_t start_seconds;
  uint64_t start_microseconds;
  std::string boot_id;

  bool operator==(const CuaDaemonGeneration&) const = default;
};

std::optional<CuaDaemonGeneration> IdentifyCuaDaemon(
    int connected_socket,
    const base::FilePath& path);

// All fence operations run under the desktop I/O lease. Record an exact
// generation before sending physical work. Clear after a terminal response or
// confirmed process exit. The record survives the browser crashing or exiting.
base::expected<std::optional<CuaDaemonGeneration>, StoreError>
ReadCuaFence(const StateDirectory& coordination);

bool RecordCuaFence(const StateDirectory& coordination,
                    const CuaDaemonGeneration& generation);
bool ClearCuaFence(const StateDirectory& coordination);

bool CuaDaemonExited(const CuaDaemonGeneration& expected);

// Use only where the caller may stop the existing daemon. This reconnects to
// the recorded generation and holds the fence through actual process exit.
bool StopFencedCuaDaemon(const CuaDaemonGeneration& expected,
                         base::TimeTicks deadline,
                         int wake_fd);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_DESKTOP_CUA_FENCE_H_
