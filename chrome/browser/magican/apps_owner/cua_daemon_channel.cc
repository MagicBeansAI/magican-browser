// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/cua_daemon_channel.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <string>
#include <string_view>

#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/posix/eintr_wrapper.h"

namespace magican::apps_owner {
namespace {

bool WaitFor(int socket,
             short events,
             base::TimeTicks deadline,
             int wake_fd,
             int cancel_fd) {
  std::array<pollfd, 3> ready = {
      {{socket, events, 0}, {wake_fd, POLLIN, 0}, {cancel_fd, POLLIN, 0}}};
  const auto remaining = deadline - base::TimeTicks::Now();
  return remaining.is_positive() &&
         HANDLE_EINTR(poll(
             ready.data(), ready.size(),
             static_cast<int>(std::min<int64_t>(
                 remaining.InMillisecondsRoundedUp(), INT_MAX)))) > 0 &&
         ready[1].revents == 0 && ready[2].revents == 0 &&
         base::TimeTicks::Now() < deadline &&
         (ready[0].revents & events) != 0;
}

}  // namespace

base::ScopedFD ConnectCuaDaemon(const base::FilePath& path,
                                base::TimeTicks deadline,
                                int wake_fd) {
  sockaddr_un address = {};
  const auto& name = path.value();
  if (!path.IsAbsolute() || name.size() >= sizeof(address.sun_path) ||
      name.find('\0') != std::string::npos) {
    return {};
  }
  address.sun_family = AF_UNIX;
  base::span(address.sun_path).first(name.size()).copy_from(base::span(name));

  base::ScopedFD socket_fd(socket(AF_UNIX, SOCK_STREAM, 0));
  constexpr int kEnabled = 1;
  if (!socket_fd.is_valid() ||
      fcntl(socket_fd.get(), F_SETFD, FD_CLOEXEC) != 0 ||
      fcntl(socket_fd.get(), F_SETFL, O_NONBLOCK) != 0 ||
      setsockopt(socket_fd.get(), SOL_SOCKET, SO_NOSIGPIPE, &kEnabled,
                 sizeof(kEnabled)) != 0) {
    return {};
  }
  if (HANDLE_EINTR(connect(socket_fd.get(),
                            reinterpret_cast<const sockaddr*>(&address),
                            sizeof(address))) != 0 && errno != EINPROGRESS) {
    return {};
  }
  int error = 0;
  socklen_t length = sizeof(error);
  if (!WaitFor(socket_fd.get(), POLLOUT, deadline, wake_fd, -1) ||
      getsockopt(socket_fd.get(), SOL_SOCKET, SO_ERROR, &error, &length) != 0 ||
      error != 0) {
    return {};
  }
  return socket_fd;
}

std::optional<base::DictValue> ExchangeCuaRequest(
    int socket,
    const base::DictValue& request,
    size_t response_limit,
    base::TimeTicks deadline,
    int wake_fd,
    int cancel_fd) {
  auto encoded = base::WriteJsonWithOptions(
      request, base::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
  if (!encoded) {
    return std::nullopt;
  }
  encoded->push_back('\n');
  std::string_view unsent(*encoded);
  while (!unsent.empty()) {
    if (!WaitFor(socket, POLLOUT, deadline, wake_fd, cancel_fd)) {
      return std::nullopt;
    }
    const ssize_t sent =
        HANDLE_EINTR(send(socket, unsent.data(), unsent.size(), MSG_DONTWAIT));
    if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      continue;
    }
    if (sent <= 0) {
      return std::nullopt;
    }
    unsent.remove_prefix(static_cast<size_t>(sent));
  }

  std::string line;
  std::array<char, 8192> chunk;
  while (WaitFor(socket, POLLIN, deadline, wake_fd, cancel_fd)) {
    const ssize_t received =
        HANDLE_EINTR(recv(socket, chunk.data(), chunk.size(), MSG_DONTWAIT));
    if (received < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      continue;
    }
    if (received <= 0) {
      return std::nullopt;
    }
    const std::string_view bytes(chunk.data(), static_cast<size_t>(received));
    const auto newline = bytes.find('\n');
    const auto prefix = bytes.substr(0, newline);
    if (prefix.size() > response_limit - line.size()) {
      return std::nullopt;
    }
    line.append(prefix);
    if (newline != std::string_view::npos) {
      if (newline + 1 != bytes.size()) {
        return std::nullopt;
      }
      return base::JSONReader::ReadDict(line, base::JSON_PARSE_RFC);
    }
  }
  return std::nullopt;
}

}  // namespace magican::apps_owner
