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
#include <utility>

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

bool IsCompatibleDaemon(const base::DictValue& metadata, pid_t peer_pid) {
  // Match the pinned CuaDriver SDK's validate_daemon_metadata(). The binary
  // release can vary when these four wire versions are identical.
  constexpr std::pair<std::string_view, std::string_view> kWireVersions[] = {
      {"contract_version", "0.8.0"},
      {"tools_list_schema_version", "1"},
      {"capability_version", "1"},
      {"mcp_protocol_version", "2025-06-18"},
  };
  for (const auto& [key, version] : kWireVersions) {
    const auto* actual = metadata.FindString(key);
    if (!actual || *actual != version) {
      return false;
    }
  }
  return metadata.FindString("driver_version") &&
         metadata.FindInt("pid") == peer_pid &&
         metadata.FindBool("embedded") == false;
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

base::expected<base::DictValue, CuaCallFailure> ExchangeCompatibleCuaCall(
    int socket,
    pid_t peer_pid,
    base::TimeTicks metadata_deadline,
    base::FunctionRef<bool()> record_fence,
    const base::DictValue& request,
    size_t response_limit,
    base::TimeDelta call_timeout,
    int wake_fd) {
  const auto response = ExchangeCuaRequest(
      socket, base::DictValue().Set("method", "metadata"), 4096,
      metadata_deadline, wake_fd);
  const auto* metadata = response && response->FindBool("ok").value_or(false)
                             ? response->FindDict("result")
                             : nullptr;
  if (!metadata || !IsCompatibleDaemon(*metadata, peer_pid)) {
    return base::unexpected(CuaCallFailure::kIncompatibleDaemon);
  }
  if (!record_fence()) {
    return base::unexpected(CuaCallFailure::kFenceUnavailable);
  }
  auto result = ExchangeCuaRequest(socket, request, response_limit,
                                  base::TimeTicks::Now() + call_timeout,
                                  wake_fd);
  if (!result) {
    return base::unexpected(CuaCallFailure::kUnconfirmedResponse);
  }
  return std::move(*result);
}

}  // namespace magican::apps_owner
