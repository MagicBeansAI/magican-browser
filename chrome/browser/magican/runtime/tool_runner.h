// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_TOOL_RUNNER_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_TOOL_RUNNER_H_

#include <stddef.h>

#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/process/process.h"
#include "base/time/time.h"

namespace magican::runtime {

// What one child run gives back. Never logged or returned whole: callers
// keep only the first line of an error.
struct ToolResult {
  // The child was spawned.
  bool launched = false;
  // The watchdog killed the child.
  bool timed_out = false;
  // The exit status; -1 when there is none.
  int exit_code = -1;
  std::string out;
  std::string err;

  bool success() const { return launched && !timed_out && exit_code == 0; }
};

// Bytes kept of each of stdout and stderr. The rest is read and dropped.
inline constexpr size_t kMaxToolOutput = 1024 * 1024;

// Runs `program` (absolute) with `args`, each added by AppendArg, stdin from
// /dev/null, and reads stdout and stderr apart. Tauri waits without a limit;
// here a child still running after `timeout` is killed with SIGKILL, reaped,
// and reported as `timed_out`. Blocking: the caller needs MayBlock and base
// sync primitives.
ToolResult RunTool(const base::FilePath& program,
                   const std::vector<std::string>& args,
                   base::TimeDelta timeout,
                   size_t max_output = kMaxToolOutput);

// SIGKILL, as tokio's kill_on_drop does, then reap; base reaps it later if
// it is not gone within two seconds. Blocking.
void KillAndReap(base::Process process);

// The first non-empty line of `text`, trimmed. Empty when there is none.
std::string_view FirstLine(std::string_view text);

// The first line Tauri would show: stderr first, then stdout.
std::string_view FirstErrorLine(const ToolResult& result);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_TOOL_RUNNER_H_
