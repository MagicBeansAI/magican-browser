// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_TOOL_RUNNER_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_TOOL_RUNNER_H_

#include <stddef.h>

#include <string>
#include <string_view>
#include <vector>

#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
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

// Where and with what a child runs (P2-02 slice 3: the package installers).
struct ToolOptions {
  // Empty keeps the browser's working directory.
  base::FilePath current_directory;
  // Set on top of the browser's environment, as tokio's Command::env does.
  base::EnvironmentMap environment;
  // Drop inherited variables before applying the map at an install boundary.
  bool clear_environment = false;
  // Starts the child as the leader of a new process group, and on a timeout
  // kills the whole group, not only the child, so an installer's own
  // children do not outlive the watchdog (P2-02 slice 3 r1 m2).
  bool new_process_group = false;
};

// RunTool with `options`.
ToolResult RunToolWith(const base::FilePath& program,
                       const std::vector<std::string>& args,
                       base::TimeDelta timeout,
                       const ToolOptions& options,
                       size_t max_output = kMaxToolOutput);

// Runs `program` with stdout and stderr both appended to `log_fd`, stdin from
// /dev/null, as the leader of a new process group. `heartbeat` runs with the
// time elapsed every `heartbeat_every` while the child runs. After `timeout`
// the whole group is killed with SIGKILL and the child is reaped, as
// SourceProcessGroup's drop does (native_runtime.rs:267-281). `out` and `err`
// stay empty. Blocking: the caller needs MayBlock and base sync primitives.
ToolResult RunLoggedTool(const base::FilePath& program,
                         const std::vector<std::string>& args,
                         base::TimeDelta timeout,
                         const ToolOptions& options,
                         int log_fd,
                         base::TimeDelta heartbeat_every,
                         base::FunctionRef<void(base::TimeDelta)> heartbeat);

// SIGKILL, as tokio's kill_on_drop does, then reap; base reaps it later if
// it is not gone within two seconds. Blocking.
void KillAndReap(base::Process process);

// The first non-empty line of `text`, trimmed. Empty when there is none.
std::string_view FirstLine(std::string_view text);

// The first line Tauri would show: stderr first, then stdout.
std::string_view FirstErrorLine(const ToolResult& result);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_TOOL_RUNNER_H_
