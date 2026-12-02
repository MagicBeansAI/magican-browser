// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_HOST_ROUTE_PROCESS_H_
#define CHROME_BROWSER_MAGICAN_HOST_HOST_ROUTE_PROCESS_H_

#include <string>

#include "base/time/time.h"
#include "base/types/expected.h"

namespace base {
class CommandLine;
}

namespace magican::host {

struct HostCommandResult {
  int exit_code = -1;
  std::string stdout_text;
  std::string stderr_text;
};

// Runs only on an admitted gateway worker. Output is capped, never logged,
// and kept separate for callers that return both streams. A negative wake fd
// disables cancellation by the listener.
base::expected<HostCommandResult, std::string> RunHostCommand(
    const base::CommandLine& command,
    base::TimeDelta timeout,
    int wake_fd);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_HOST_ROUTE_PROCESS_H_
