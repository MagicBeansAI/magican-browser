// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_route_process.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <utility>

#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#include "base/process/kill.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/strings/string_view_util.h"
#include "base/threading/scoped_blocking_call.h"

namespace magican::host {
namespace {

constexpr size_t kMaxCommandOutput = 2 * 1024 * 1024;
constexpr auto kExitPoll = base::Milliseconds(50);

bool CreateOutputPipe(base::ScopedFD& read_end, base::ScopedFD& write_end) {
  if (!base::CreatePipe(&read_end, &write_end, /*non_blocking=*/true)) {
    return false;
  }
  const int flags = fcntl(write_end.get(), F_GETFL);
  return flags >= 0 &&
         fcntl(write_end.get(), F_SETFL, flags & ~O_NONBLOCK) == 0;
}

bool Drain(base::ScopedFD& fd, std::string& output) {
  std::array<char, 8192> buffer;
  const ssize_t n = HANDLE_EINTR(read(fd.get(), buffer.data(), buffer.size()));
  if (n == 0) {
    fd.reset();
    return true;
  }
  if (n < 0) {
    return errno == EAGAIN || errno == EWOULDBLOCK;
  }
  const auto count = static_cast<size_t>(n);
  if (output.size() + count > kMaxCommandOutput) {
    return false;
  }
  output.append(base::as_string_view(base::span(buffer).first(count)));
  return true;
}

}  // namespace

base::expected<HostCommandResult, std::string> RunHostCommand(
    const base::CommandLine& command,
    base::TimeDelta timeout,
    int wake_fd) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  pollfd wake = {wake_fd, POLLIN, 0};
  if (wake_fd >= 0 && HANDLE_EINTR(poll(&wake, 1, 0)) != 0) {
    return base::unexpected("Host command cancelled");
  }
  base::ScopedFD stdout_read, stdout_write, stderr_read, stderr_write;
  base::ScopedFD input(HANDLE_EINTR(open("/dev/null", O_RDONLY | O_CLOEXEC)));
  if (!input.is_valid() || !CreateOutputPipe(stdout_read, stdout_write) ||
      !CreateOutputPipe(stderr_read, stderr_write)) {
    return base::unexpected("Could not prepare host command pipes");
  }
  base::LaunchOptions options;
  options.new_process_group = true;
  options.fds_to_remap = {{input.get(), STDIN_FILENO},
                          {stdout_write.get(), STDOUT_FILENO},
                          {stderr_write.get(), STDERR_FILENO}};
  base::Process child = base::LaunchProcess(command, options);
  if (!child.IsValid()) {
    return base::unexpected("Could not start host command");
  }
  stdout_write.reset();
  stderr_write.reset();

  const auto deadline = base::TimeTicks::Now() + timeout;
  HostCommandResult result;
  while (base::TimeTicks::Now() < deadline) {
    if (!stdout_read.is_valid() && !stderr_read.is_valid() &&
        child.WaitForExitWithTimeout(base::TimeDelta(), &result.exit_code)) {
      return result;
    }
    std::array<pollfd, 3> fds = {{{stdout_read.get(), POLLIN, 0},
                                  {stderr_read.get(), POLLIN, 0},
                                  {wake_fd, POLLIN, 0}}};
    const auto remaining = deadline - base::TimeTicks::Now();
    if (!remaining.is_positive()) {
      break;
    }
    // Once both streams close the only interesting events are process exit
    // and shutdown. Reap the child with bounded polling.
    const int ready =
        poll(fds.data(), fds.size(),
             static_cast<int>(
                 std::min(remaining, kExitPoll).InMillisecondsRoundedUp()));
    if (ready < 0 && errno == EINTR) {
      continue;
    }
    if (ready < 0 || fds[2].revents ||
        (fds[0].revents && !Drain(stdout_read, result.stdout_text)) ||
        (fds[1].revents && !Drain(stderr_read, result.stderr_text))) {
      kill(-child.Pid(), SIGKILL);
      base::EnsureProcessTerminated(std::move(child));
      return base::unexpected("Host command cancelled or output unavailable");
    }
  }
  kill(-child.Pid(), SIGKILL);
  base::EnsureProcessTerminated(std::move(child));
  return base::unexpected("Host command timed out");
}

}  // namespace magican::host
