// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/host_relay_session.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/files/scoped_file.h"
#include "base/logging.h"
#include "base/posix/eintr_wrapper.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/strings/string_view_util.h"
#include "base/time/time.h"
#include "chrome/browser/magican/runtime/container_runtime.h"
#include "chrome/browser/magican/runtime/host_relay.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "chrome/browser/magican/runtime/tool_runner.h"

namespace magican::runtime {
namespace {

// container_host_relay.rs:203,189,137,124,163.
constexpr base::TimeDelta kIdleWait = base::Seconds(5);
constexpr base::TimeDelta kRecheck = base::Seconds(2);
constexpr base::TimeDelta kReadyTimeout = base::Seconds(20);
constexpr base::TimeDelta kGatewayTimeout = base::Seconds(130);
constexpr base::TimeDelta kWriteTimeout = base::Seconds(15);

constexpr char kUnavailable[] = "desktop gateway unavailable";
constexpr char kFailed[] = "gateway response failed";
constexpr char kTooLarge[] = "gateway response too large";

enum class Wait { kReady, kTimeout, kWoken, kRetarget, kFailed };

int PollTimeout(base::TimeDelta left) {
  return static_cast<int>(std::clamp<int64_t>(left.InMillisecondsRoundedUp(), 0,
                                              std::numeric_limits<int>::max()));
}

bool SetNonBlocking(int fd) {
  const int flags = fcntl(fd, F_GETFL);
  return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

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

// Waits for one fd while watching the wake pipe and, every 2 s, the target
// (Tauri's select! against a 2 s sleep, :184-198).
class RelayIo {
 public:
  RelayIo(int wake_fd, RelayTargetCallback target, RelayTarget current)
      : wake_fd_(wake_fd),
        target_(std::move(target)),
        current_(std::move(current)),
        next_check_(base::TimeTicks::Now() + kRecheck) {}

  Wait WaitFor(int fd, short events, base::TimeTicks deadline) {
    while (true) {
      base::TimeTicks now = base::TimeTicks::Now();
      if (now >= deadline) {
        return Wait::kTimeout;
      }
      if (now >= next_check_) {
        const std::optional<RelayTarget> latest = target_.Run();
        if (!latest || latest->container_name != current_.container_name ||
            latest->runtime_root != current_.runtime_root) {
          // Dropping the session closes stdin and kills only its exec.
          return Wait::kRetarget;
        }
        now = base::TimeTicks::Now();
        next_check_ = now + kRecheck;
      }
      const base::TimeTicks until = std::min(deadline, next_check_);
      std::array<pollfd, 2> fds = {{
          {fd, events, 0},
          {wake_fd_, POLLIN, 0},
      }};
      const int ready =
          HANDLE_EINTR(poll(fds.data(), fds.size(), PollTimeout(until - now)));
      if (ready < 0) {
        return Wait::kFailed;
      }
      if (fds[1].revents) {
        return Wait::kWoken;
      }
      if (fds[0].revents) {
        return Wait::kReady;
      }
    }
  }

 private:
  const int wake_fd_;
  const RelayTargetCallback target_;
  const RelayTarget current_;
  base::TimeTicks next_check_;
};

bool Interrupted(Wait wait) {
  return wait == Wait::kWoken || wait == Wait::kRetarget;
}

// One frame, newline included, from the worker's stdout.
Wait ReadFrame(RelayIo& io,
               int fd,
               std::string& pending,
               std::string& line,
               base::TimeTicks deadline) {
  std::array<char, 16 * 1024> buffer;
  while (true) {
    const size_t newline = pending.find('\n');
    if (newline != std::string::npos) {
      if (newline + 1 > kRelayMaxFrame) {
        return Wait::kFailed;
      }
      line.assign(pending, 0, newline + 1);
      pending.erase(0, newline + 1);
      return Wait::kReady;
    }
    if (pending.size() >= kRelayMaxFrame) {
      return Wait::kFailed;
    }
    const Wait wait = io.WaitFor(fd, POLLIN, deadline);
    if (wait != Wait::kReady) {
      return wait;
    }
    const ssize_t n = HANDLE_EINTR(read(fd, buffer.data(), buffer.size()));
    if (n == 0) {
      return Wait::kFailed;
    }
    if (n < 0) {
      if (errno == EAGAIN) {
        continue;
      }
      return Wait::kFailed;
    }
    pending.append(
        base::as_string_view(base::span(buffer).first(static_cast<size_t>(n))));
  }
}

Wait WriteAll(RelayIo& io,
              int fd,
              std::string_view data,
              base::TimeTicks deadline) {
  while (!data.empty()) {
    const Wait wait = io.WaitFor(fd, POLLOUT, deadline);
    if (wait != Wait::kReady) {
      return wait;
    }
    const ssize_t n = HANDLE_EINTR(write(fd, data.data(), data.size()));
    if (n < 0) {
      if (errno == EAGAIN) {
        continue;
      }
      return Wait::kFailed;
    }
    data.remove_prefix(static_cast<size_t>(n));
  }
  return Wait::kReady;
}

// The reqwest call of forward() (:86-106): 127.0.0.1:3017 only, no proxy,
// no redirect, 130 s in all. `interrupted` records a wake or a retarget.
// `token`, when not empty, goes only into this loopback request.
GatewayResponse CallGateway(RelayIo& io,
                            Wait& interrupted,
                            std::string_view method,
                            std::string_view path,
                            std::string_view body,
                            std::string_view token) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + kGatewayTimeout;
  base::ScopedFD fd(socket(AF_INET, SOCK_STREAM, 0));
  if (!fd.is_valid()) {
    return base::unexpected(std::string(kUnavailable));
  }
  fcntl(fd.get(), F_SETFD, FD_CLOEXEC);
  const int one = 1;
  setsockopt(fd.get(), SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
  if (!SetNonBlocking(fd.get())) {
    return base::unexpected(std::string(kUnavailable));
  }
  sockaddr_in address = {};
  address.sin_len = sizeof(address);
  address.sin_family = AF_INET;
  address.sin_port = htons(kRelayGatewayPort);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (connect(fd.get(), reinterpret_cast<const sockaddr*>(&address),
              sizeof(address)) != 0) {
    if (errno != EINPROGRESS) {
      return base::unexpected(std::string(kUnavailable));
    }
    const Wait wait = io.WaitFor(fd.get(), POLLOUT, deadline);
    if (wait != Wait::kReady) {
      if (Interrupted(wait)) {
        interrupted = wait;
      }
      return base::unexpected(std::string(kUnavailable));
    }
    int error = 0;
    socklen_t length = sizeof(error);
    if (getsockopt(fd.get(), SOL_SOCKET, SO_ERROR, &error, &length) != 0 ||
        error != 0) {
      return base::unexpected(std::string(kUnavailable));
    }
  }
  const Wait sent = WriteAll(
      io, fd.get(), BuildGatewayRequest(method, path, body, token), deadline);
  if (sent != Wait::kReady) {
    if (Interrupted(sent)) {
      interrupted = sent;
    }
    return base::unexpected(std::string(kUnavailable));
  }
  std::string raw;
  std::array<char, 16 * 1024> buffer;
  while (true) {
    const Wait wait = io.WaitFor(fd.get(), POLLIN, deadline);
    if (wait != Wait::kReady) {
      if (Interrupted(wait)) {
        interrupted = wait;
      }
      return base::unexpected(
          std::string(raw.empty() ? kUnavailable : kFailed));
    }
    const ssize_t n =
        HANDLE_EINTR(read(fd.get(), buffer.data(), buffer.size()));
    if (n == 0) {
      break;
    }
    if (n < 0) {
      if (errno == EAGAIN) {
        continue;
      }
      return base::unexpected(
          std::string(raw.empty() ? kUnavailable : kFailed));
    }
    raw.append(
        base::as_string_view(base::span(buffer).first(static_cast<size_t>(n))));
    if (raw.size() > kMaxGatewayHeaderBytes + kRelayResponseLimit) {
      return base::unexpected(std::string(kTooLarge));
    }
  }
  return ParseGatewayResponse(raw);
}

// session() (:109-168). Returns how it ended.
Wait RunSession(int wake_fd,
                const RelayTarget& target,
                const RelayTargetCallback& target_callback) {
  base::ScopedFD stdin_read, stdin_write, stdout_read, stdout_write;
  if (!MakePipe(stdin_read, stdin_write) ||
      !MakePipe(stdout_read, stdout_write)) {
    return Wait::kFailed;
  }
  base::ScopedFD null_fd(HANDLE_EINTR(open("/dev/null", O_WRONLY | O_CLOEXEC)));
  if (!null_fd.is_valid()) {
    return Wait::kFailed;
  }
  // AppendArg only: CommandLine(argv) would treat `-u` and `-c` as switches.
  base::CommandLine command{target.program};
  for (const std::string& arg :
       HostRelayArgs(target.container_name, HostRelayWorker())) {
    command.AppendArg(arg);
  }
  base::LaunchOptions options;
  options.fds_to_remap.emplace_back(stdin_read.get(), STDIN_FILENO);
  options.fds_to_remap.emplace_back(stdout_write.get(), STDOUT_FILENO);
  options.fds_to_remap.emplace_back(null_fd.get(), STDERR_FILENO);
  base::Process process = base::LaunchProcess(command, options);
  stdin_read.reset();
  stdout_write.reset();
  null_fd.reset();
  if (!process.IsValid()) {
    return Wait::kFailed;
  }
  // A write to an exec that has gone returns EPIPE, never SIGPIPE.
  fcntl(stdin_write.get(), F_SETNOSIGPIPE, 1);
  if (!SetNonBlocking(stdin_write.get()) ||
      !SetNonBlocking(stdout_read.get())) {
    KillAndReap(std::move(process));
    return Wait::kFailed;
  }

  RelayIo io(wake_fd, target_callback, target);
  std::string pending;
  std::string line;
  Wait wait = ReadFrame(io, stdout_read.get(), pending, line,
                        base::TimeTicks::Now() + kReadyTimeout);
  if (wait == Wait::kReady && !IsRelayReadyFrame(line)) {
    wait = Wait::kFailed;
  }
  if (wait == Wait::kReady) {
    VLOG(1) << "magican relay: ready on container loopback:3017";
  }
  while (wait == Wait::kReady) {
    wait =
        ReadFrame(io, stdout_read.get(), pending, line, base::TimeTicks::Max());
    if (wait != Wait::kReady) {
      break;
    }
    const std::optional<RelayRequest> request = ParseRelayRequest(line);
    if (!request) {
      wait = Wait::kFailed;
      break;
    }
    Wait interrupted = Wait::kReady;
    // X1 r1 I1: read for each guarded request, as Desktop reads the
    // browser owner's file (host_gateway_auth.rs:197-205), so a restarted
    // owner's new token is used.
    const std::pair<int, std::string> answer = ForwardRelayRequest(
        *request,
        [&target] { return ReadHostGatewayToken(target.runtime_root); },
        [&io, &interrupted](std::string_view method, std::string_view path,
                            std::string_view body, std::string_view token) {
          return CallGateway(io, interrupted, method, path, body, token);
        });
    if (interrupted != Wait::kReady) {
      wait = interrupted;
      break;
    }
    wait = WriteAll(io, stdin_write.get(),
                    RelayResponseFrame(answer.first, answer.second),
                    base::TimeTicks::Now() + kWriteTimeout);
  }
  // Dropping the session closes stdin and kills only its exec (:195).
  stdin_write.reset();
  stdout_read.reset();
  KillAndReap(std::move(process));
  return wait;
}

}  // namespace

RelayTarget::RelayTarget() = default;
RelayTarget::RelayTarget(base::FilePath program,
                         std::string container_name,
                         base::FilePath runtime_root)
    : program(std::move(program)),
      container_name(std::move(container_name)),
      runtime_root(std::move(runtime_root)) {}
RelayTarget::RelayTarget(const RelayTarget&) = default;
RelayTarget& RelayTarget::operator=(const RelayTarget&) = default;
RelayTarget::~RelayTarget() = default;

void RunHostRelayLoop(int wake_fd, const RelayTargetCallback& target) {
  while (true) {
    if (const std::optional<RelayTarget> current = target.Run()) {
      const Wait ended = RunSession(wake_fd, *current, target);
      if (ended == Wait::kWoken) {
        return;
      }
      if (ended != Wait::kRetarget) {
        VLOG(1) << "magican relay: session ended; will retry";
      }
    }
    pollfd wake = {wake_fd, POLLIN, 0};
    if (HANDLE_EINTR(poll(&wake, 1, PollTimeout(kIdleWait))) != 0) {
      // Woken, hung up, or poll failed: stop.
      return;
    }
  }
}

}  // namespace magican::runtime
