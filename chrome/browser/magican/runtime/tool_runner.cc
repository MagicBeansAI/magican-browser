// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/tool_runner.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#include "base/process/kill.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/strings/string_split.h"
#include "base/strings/string_view_util.h"
#include "base/threading/scoped_blocking_call.h"

namespace magican::runtime {
namespace {

// How long a killed child gets to be reaped here before base takes over.
constexpr base::TimeDelta kReapWait = base::Seconds(2);

bool MakePipe(base::ScopedFD& read_end, base::ScopedFD& write_end) {
  int fds[2] = {-1, -1};
  if (pipe(fds) != 0) {
    return false;
  }
  read_end.reset(fds[0]);
  write_end.reset(fds[1]);
  fcntl(read_end.get(), F_SETFD, FD_CLOEXEC);
  fcntl(write_end.get(), F_SETFD, FD_CLOEXEC);
  return true;
}

int PollTimeout(base::TimeDelta left) {
  return static_cast<int>(std::min<int64_t>(left.InMillisecondsRoundedUp(),
                                            std::numeric_limits<int>::max()));
}

// One read from `fd` into `sink`, keeping at most `max_output` bytes. False
// at end of file or on an error.
bool ReadSome(int fd, std::string& sink, size_t max_output) {
  std::array<char, 4096> buffer;
  const ssize_t n = HANDLE_EINTR(read(fd, buffer.data(), buffer.size()));
  if (n <= 0) {
    return false;
  }
  const std::string_view chunk =
      base::as_string_view(base::span(buffer).first(static_cast<size_t>(n)));
  if (sink.size() < max_output) {
    sink.append(chunk.substr(0, max_output - sink.size()));
  }
  return true;
}

// On a timeout. A group leader not yet reaped keeps its pgid, so the group
// signal cannot reach a recycled one.
void KillTimedOut(base::Process process, bool whole_group) {
  if (whole_group) {
    kill(-process.Pid(), SIGKILL);
  }
  KillAndReap(std::move(process));
}

// Never CommandLine(argv): that parses `-k`, `-9` and friends as switches.
base::CommandLine CommandFor(const base::FilePath& program,
                             const std::vector<std::string>& args) {
  base::CommandLine command{program};
  for (const std::string& arg : args) {
    command.AppendArg(arg);
  }
  return command;
}

}  // namespace

ToolResult RunTool(const base::FilePath& program,
                   const std::vector<std::string>& args,
                   base::TimeDelta timeout,
                   size_t max_output) {
  return RunToolWith(program, args, timeout, ToolOptions(), max_output);
}

ToolResult RunToolWith(const base::FilePath& program,
                       const std::vector<std::string>& args,
                       base::TimeDelta timeout,
                       const ToolOptions& tool_options,
                       size_t max_output) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  ToolResult result;
  if (program.empty() || !program.IsAbsolute()) {
    return result;
  }
  base::ScopedFD out_read, out_write, err_read, err_write;
  if (!MakePipe(out_read, out_write) || !MakePipe(err_read, err_write)) {
    return result;
  }
  const base::CommandLine command = CommandFor(program, args);
  base::LaunchOptions options;
  options.current_directory = tool_options.current_directory;
  options.environment = tool_options.environment;
  options.clear_environment = tool_options.clear_environment;
  options.new_process_group = tool_options.new_process_group;
  // stdin is /dev/null when it is not remapped (launch_mac.cc).
  options.fds_to_remap.emplace_back(out_write.get(), STDOUT_FILENO);
  options.fds_to_remap.emplace_back(err_write.get(), STDERR_FILENO);
  base::Process process = base::LaunchProcess(command, options);
  // The parent's write ends go now, so the reads below see end of file.
  out_write.reset();
  err_write.reset();
  if (!process.IsValid()) {
    return result;
  }
  result.launched = true;

  const base::TimeTicks deadline = base::TimeTicks::Now() + timeout;
  bool out_open = true;
  bool err_open = true;
  bool read_failed = false;
  while (out_open || err_open) {
    const base::TimeDelta left = deadline - base::TimeTicks::Now();
    if (!left.is_positive()) {
      result.timed_out = true;
      break;
    }
    // poll() skips a negative fd.
    std::array<pollfd, 2> fds = {{
        {out_open ? out_read.get() : -1, POLLIN, 0},
        {err_open ? err_read.get() : -1, POLLIN, 0},
    }};
    const int ready =
        HANDLE_EINTR(poll(fds.data(), fds.size(), PollTimeout(left)));
    if (ready < 0) {
      read_failed = true;
      break;
    }
    if (out_open && fds[0].revents) {
      out_open = ReadSome(out_read.get(), result.out, max_output);
    }
    if (err_open && fds[1].revents) {
      err_open = ReadSome(err_read.get(), result.err, max_output);
    }
  }
  if (result.timed_out || read_failed) {
    KillTimedOut(std::move(process), tool_options.new_process_group);
    return result;
  }
  // Both pipes are closed; the child is exiting or has handed them on.
  int exit_code = -1;
  const base::TimeDelta left =
      std::max(deadline - base::TimeTicks::Now(), base::TimeDelta());
  if (!process.WaitForExitWithTimeout(left, &exit_code)) {
    result.timed_out = true;
    KillTimedOut(std::move(process), tool_options.new_process_group);
    return result;
  }
  result.exit_code = exit_code;
  return result;
}

ToolResult RunLoggedTool(const base::FilePath& program,
                         const std::vector<std::string>& args,
                         base::TimeDelta timeout,
                         const ToolOptions& tool_options,
                         int log_fd,
                         base::TimeDelta heartbeat_every,
                         base::FunctionRef<void(base::TimeDelta)> heartbeat) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  ToolResult result;
  if (program.empty() || !program.IsAbsolute() || log_fd < 0 ||
      !heartbeat_every.is_positive()) {
    return result;
  }
  base::LaunchOptions options;
  options.current_directory = tool_options.current_directory;
  options.environment = tool_options.environment;
  options.clear_environment = tool_options.clear_environment;
  options.new_process_group = true;
  options.fds_to_remap.emplace_back(log_fd, STDOUT_FILENO);
  options.fds_to_remap.emplace_back(log_fd, STDERR_FILENO);
  base::Process process =
      base::LaunchProcess(CommandFor(program, args), options);
  if (!process.IsValid()) {
    return result;
  }
  result.launched = true;
  const base::TimeTicks started = base::TimeTicks::Now();
  const base::TimeTicks deadline = started + timeout;
  // tokio::time::interval ticks at once, then every period.
  heartbeat(base::TimeDelta());
  while (true) {
    const base::TimeDelta left = deadline - base::TimeTicks::Now();
    if (!left.is_positive()) {
      break;
    }
    int exit_code = -1;
    if (process.WaitForExitWithTimeout(std::min(left, heartbeat_every),
                                       &exit_code)) {
      result.exit_code = exit_code;
      return result;
    }
    heartbeat(base::TimeTicks::Now() - started);
  }
  result.timed_out = true;
  // The installer leads its own group: its builds go with it.
  KillTimedOut(std::move(process), /*whole_group=*/true);
  return result;
}

void KillAndReap(base::Process process) {
  kill(process.Pid(), SIGKILL);
  if (!process.WaitForExitWithTimeout(kReapWait, nullptr)) {
    base::EnsureProcessTerminated(std::move(process));
  }
}

std::string_view FirstLine(std::string_view text) {
  const std::vector<std::string_view> lines = base::SplitStringPiece(
      text, "\r\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
  return lines.empty() ? std::string_view() : lines.front();
}

std::string_view FirstErrorLine(const ToolResult& result) {
  const std::string_view line = FirstLine(result.err);
  return line.empty() ? FirstLine(result.out) : line;
}

}  // namespace magican::runtime
