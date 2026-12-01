// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_gateway_server.h"

#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/base_paths.h"
#include "base/containers/span.h"
#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/logging.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/path_service.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "base/task/thread_pool.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "chrome/browser/magican/host/app_open_bridge.h"
#include "chrome/browser/magican/host/forward_table.h"
#include "chrome/browser/magican/host/host_gateway_request.h"
#include "chrome/browser/magican/host/host_routes.h"
#include "chrome/browser/magican/host/token_files.h"
#include "chrome/browser/magican/settings/settings_store.h"

namespace magican::host {
namespace {

constexpr uint16_t kPublicPort = 3017;
constexpr uint16_t kDesktopPort = 3018;
constexpr int kConnectionLimit = 32;
constexpr auto kIoDeadline = base::Seconds(15);
// Tauri's read and write deadlines do not include time spent in its handler.
constexpr auto kResponseStartDeadline = base::Seconds(130);
constexpr base::TaskTraits kSocketTaskTraits{
    base::MayBlock(), base::TaskPriority::USER_VISIBLE,
    base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN};

struct ServerState : base::RefCountedThreadSafe<ServerState> {
  ServerState(base::ScopedFD wake, GatewayTokens tokens)
      : wake(std::move(wake)), tokens(std::move(tokens)) {}

  const base::ScopedFD wake;
  const GatewayTokens tokens;
  std::atomic<int> active{0};

 private:
  friend class base::RefCountedThreadSafe<ServerState>;
  ~ServerState() = default;
};

sockaddr_in Loopback(uint16_t port) {
  sockaddr_in address = {};
  address.sin_len = sizeof(address);
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  return address;
}

bool SetSocketOptions(int fd) {
  constexpr int kEnabled = 1;
  return base::SetNonBlocking(fd) && base::SetCloseOnExec(fd) &&
         setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &kEnabled,
                    sizeof(kEnabled)) == 0;
}

base::ScopedFD NewSocket() {
  base::ScopedFD fd(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
  if (!fd.is_valid() || !SetSocketOptions(fd.get())) {
    return {};
  }
  return fd;
}

// Closing the write end produces a persistent POLLHUP for every reader.
bool WaitFor(int fd, short events, int wake, base::TimeTicks deadline = {}) {
  std::array<pollfd, 2> fds = {{{fd, events, 0}, {wake, POLLIN, 0}}};
  for (;;) {
    int timeout = -1;
    if (!deadline.is_null()) {
      const auto remaining = deadline - base::TimeTicks::Now();
      if (!remaining.is_positive()) {
        return false;
      }
      timeout = static_cast<int>(
          std::min<int64_t>(remaining.InMillisecondsRoundedUp(), INT_MAX));
    }
    base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
    const int result = poll(fds.data(), fds.size(), timeout);
    if (result < 0 && errno == EINTR) {
      continue;
    }
    return result > 0 && !fds[1].revents &&
           (fds[0].revents & (events | POLLHUP | POLLERR));
  }
}

bool Stopping(int wake) {
  pollfd fd{wake, POLLIN, 0};
  return HANDLE_EINTR(poll(&fd, 1, 0)) != 0;
}

ssize_t Receive(int fd,
                base::span<char> buffer,
                int wake,
                base::TimeTicks deadline) {
  while (WaitFor(fd, POLLIN, wake, deadline)) {
    const ssize_t n = recv(fd, buffer.data(), buffer.size(), 0);
    if (n >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
      return n;
    }
  }
  return -1;
}

bool SendAll(int fd,
             base::span<const char> bytes,
             int wake,
             base::TimeTicks deadline) {
  while (!bytes.empty() && WaitFor(fd, POLLOUT, wake, deadline)) {
    const ssize_t n = send(fd, bytes.data(), bytes.size(), 0);
    if (n > 0) {
      bytes = bytes.subspan(static_cast<size_t>(n));
    } else if (n == 0 ||
               (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
      return false;
    }
  }
  return bytes.empty();
}

std::optional<settings::RouteSettings> LoadRouteSettings() {
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  base::FilePath home;
  if (const auto value = env->GetVar("HOME"); value && !value->empty()) {
    const base::FilePath from_env(*value);
    if (from_env.IsAbsolute()) {
      home = from_env;
    }
  }
  if (home.empty()) {
    base::PathService::Get(base::DIR_HOME, &home);
  }
  if (home.empty() || !home.IsAbsolute()) {
    return {};
  }
  const auto document =
      settings::ReadConfigFile(settings::ConfigPathForHome(home, "macos"));
  if (!document.has_value()) {
    return {};
  }
  return settings::ReadRouteSettings(*document);
}

void SendRouteReply(int fd, int wake, const RouteReply& route) {
  const std::string retry =
      route.retry_after_seconds
          ? base::StrCat({"\r\nRetry-After: ",
                          base::NumberToString(*route.retry_after_seconds)})
          : std::string();
  const std::string reply = base::StrCat(
      {"HTTP/1.1 ", base::NumberToString(route.status), " ", route.reason,
       "\r\nContent-Type: application/json", retry,
       "\r\nContent-Length: ", base::NumberToString(route.body.size()),
       "\r\nConnection: close\r\n\r\n", route.body});
  SendAll(fd, reply, wake, base::TimeTicks::Now() + kIoDeadline);
}

void SendError(int fd,
               int wake,
               std::string_view status,
               std::string_view detail) {
  // Status and detail are fixed strings from this file.
  const std::string body =
      base::StrCat({R"({"ok":false,"error":")", detail, R"("})"});
  const std::string reply =
      base::StrCat({"HTTP/1.1 ", status,
                    "\r\nContent-Type: application/json\r\nContent-Length: ",
                    base::NumberToString(body.size()),
                    "\r\nConnection: close\r\n\r\n", body});
  SendAll(fd, reply, wake, base::TimeTicks::Now() + kIoDeadline);
}

base::ScopedFD ConnectToDesktop(int wake, base::TimeTicks deadline) {
  base::ScopedFD fd = NewSocket();
  if (!fd.is_valid()) {
    return {};
  }
  const sockaddr_in destination = Loopback(kDesktopPort);
  if (connect(fd.get(), reinterpret_cast<const sockaddr*>(&destination),
              sizeof(destination)) == 0) {
    return fd;
  }
  int error = 0;
  socklen_t size = sizeof(error);
  if ((errno == EINPROGRESS || errno == EINTR) &&
      WaitFor(fd.get(), POLLOUT, wake, deadline) &&
      getsockopt(fd.get(), SOL_SOCKET, SO_ERROR, &error, &size) == 0 &&
      error == 0) {
    return fd;
  }
  return {};
}

base::ScopedFD SendDesktopRequest(std::string_view request, int wake) {
  const auto deadline = base::TimeTicks::Now() + kIoDeadline;
  base::ScopedFD desktop = ConnectToDesktop(wake, deadline);
  if (!desktop.is_valid() || !SendAll(desktop.get(), request, wake, deadline)) {
    return {};
  }
  // The original admitted frame is authoritative. No other bytes can follow.
  shutdown(desktop.get(), SHUT_WR);
  return desktop;
}

void ForwardRequest(int client, std::string_view request, int wake) {
  base::ScopedFD desktop = SendDesktopRequest(request, wake);
  if (!desktop.is_valid()) {
    SendError(client, wake, "502 Bad Gateway", "desktop gateway unavailable");
    return;
  }

  std::array<char, 8192> buffer;
  ssize_t n = Receive(desktop.get(), buffer, wake,
                      base::TimeTicks::Now() + kResponseStartDeadline);
  if (n <= 0) {
    SendError(client, wake, "502 Bad Gateway", "desktop gateway unavailable");
    return;
  }
  const auto write_deadline = base::TimeTicks::Now() + kIoDeadline;
  do {
    if (!SendAll(client, base::span(buffer).first(static_cast<size_t>(n)), wake,
                 write_deadline)) {
      return;
    }
    n = Receive(desktop.get(), buffer, wake, write_deadline);
  } while (n > 0);
}

std::optional<PermissionWords> ReadDesktopPermissions(std::string_view request,
                                                      int wake) {
  constexpr size_t kMaxPermissionReply = 16 * 1024;
  base::ScopedFD desktop = SendDesktopRequest(request, wake);
  if (!desktop.is_valid()) {
    return std::nullopt;
  }

  auto deadline = base::TimeTicks::Now() + kResponseStartDeadline;
  std::array<char, 8192> buffer;
  std::string response;
  for (;;) {
    const ssize_t n = Receive(desktop.get(), buffer, wake, deadline);
    if (n == 0) {
      return ParseDesktopPermissionReply(response);
    }
    if (n < 0 ||
        static_cast<size_t>(n) > kMaxPermissionReply - response.size()) {
      return std::nullopt;
    }
    if (response.empty()) {
      deadline = base::TimeTicks::Now() + kIoDeadline;
    }
    response.append(
        base::as_string_view(base::span(buffer).first(static_cast<size_t>(n))));
  }
}

void ServeChecked(int fd, int wake, std::string_view request) {
  const auto parsed = ParseGatewayRequestHead(request);
  if (!parsed) {
    return;
  }
  const GatewayRequestHead& head = *parsed;
  const size_t header_end = request.find("\r\n\r\n");
  const std::string_view body = header_end == std::string_view::npos
                                    ? std::string_view()
                                    : request.substr(header_end + 4);

  std::optional<settings::RouteSettings> settings;
  PermissionWords words;
  if (head.method == "GET" && head.path == "/host/permissions/status") {
    const BrowserPermissionRows browser_rows =
        BrowserOwnedPermissionRows(&IsCheckedHostRoute);
    if (!browser_rows.any()) {
      ForwardRequest(fd, request, wake);
      return;
    }
    auto desktop = ReadDesktopPermissions(request, wake);
    if (!desktop) {
      SendError(fd, wake, "502 Bad Gateway",
                "desktop permission status unavailable");
      return;
    }
    words = MergePermissionWords(std::move(*desktop),
                                 ReadBrowserPermissionWords(browser_rows),
                                 browser_rows);
  } else if (head.method == "GET" && (head.path == "/host/runtime/endpoints" ||
                                      head.path == "/host/status" ||
                                      head.path == "/host/presence/status")) {
    settings = LoadRouteSettings();
  }

  std::optional<RouteReply> reply = ReplyForAppOpen(
      head.method, head.path, body, &magican::shell::OpenAppPath);
  if (!reply) {
    reply = ReplyForRoute(head.method, head.path, true, settings, words);
  }
  if (!reply) {
    SendError(fd, wake, "502 Bad Gateway", "browser handler unavailable");
    return;
  }
  SendRouteReply(fd, wake, *reply);
}

void ServeConnection(base::ScopedFD fd,
                     scoped_refptr<ServerState> state,
                     base::TimeTicks accepted_at) {
  base::ScopedClosureRunner release(base::BindOnce(
      [](const scoped_refptr<ServerState>& state) {
        state->active.fetch_sub(1, std::memory_order_relaxed);
      },
      state));
  const int wake = state->wake.get();
  const auto deadline = accepted_at + kIoDeadline;
  std::array<char, 8192> buffer;
  std::string request;
  size_t frame_size = 0;
  size_t received = 0;
  bool checked = false;
  RequestAdmission admission = RequestAdmission::kAllowed;
  while (frame_size == 0 || received < frame_size) {
    const ssize_t n = Receive(fd.get(), buffer, wake, deadline);
    if (n <= 0) {
      return;
    }
    const auto bytes = base::span(buffer).first(static_cast<size_t>(n));
    received += bytes.size();
    if (admission == RequestAdmission::kAllowed) {
      request.append(base::as_string_view(bytes));
    }
    if (frame_size == 0) {
      auto head = ParseGatewayRequestHead(request);
      if (!head.has_value()) {
        if (head.error() == RequestFrameError::kIncompleteHead) {
          continue;
        }
        // Tauri closes malformed or oversized requests without a status.
        return;
      }
      frame_size = head->frame_size;
      checked = IsCheckedHostRoute(head->method, head->path);
      admission = AdmitGatewayRequest(*head, state->tokens.host,
                                      state->tokens.messages);
    }
    if (received > frame_size) {
      return;
    }
  }
  // Reject pipelined bytes that arrived separately from the final read.
  // Subsequent bytes are never read or forwarded.
  if (HANDLE_EINTR(recv(fd.get(), buffer.data(), 1, MSG_PEEK)) > 0) {
    return;
  }
  switch (admission) {
    case RequestAdmission::kHostToken:
      SendError(
          fd.get(), wake, "403 Forbidden",
          "host gateway request requires the desktop's local runtime token");
      return;
    case RequestAdmission::kMessagesToken:
      SendError(fd.get(), wake, "403 Forbidden",
                "Messages queries require the desktop's local runtime token");
      return;
    case RequestAdmission::kAllowed:
      break;
  }
  if (checked) {
    ServeChecked(fd.get(), wake, request);
    return;
  }
  ForwardRequest(fd.get(), request, wake);
}

void RunHostGateway(base::ScopedFD wake) {
  const base::FilePath root = ResolveGatewayRuntimeRoot();
  if (!BrowserOwnsHostGateway(root) || Stopping(wake.get())) {
    return;
  }
  base::ScopedFD listener = NewSocket();
  const sockaddr_in address = Loopback(kPublicPort);
  constexpr int kEnabled = 1;
  if (!listener.is_valid() ||
      setsockopt(listener.get(), SOL_SOCKET, SO_REUSEADDR, &kEnabled,
                 sizeof(kEnabled)) != 0 ||
      bind(listener.get(), reinterpret_cast<const sockaddr*>(&address),
           sizeof(address)) != 0 ||
      listen(listener.get(), kConnectionLimit) != 0) {
    PLOG(WARNING) << "Magican host gateway could not bind 127.0.0.1:3017";
    return;
  }
  std::optional<GatewayTokens> tokens = PublishGatewayTokens(root);
  if (!tokens) {
    LOG(WARNING) << "Magican host gateway token publication failed";
    return;
  }
  auto state =
      base::MakeRefCounted<ServerState>(std::move(wake), std::move(*tokens));
  while (WaitFor(listener.get(), POLLIN, state->wake.get())) {
    sockaddr_in peer = {};
    socklen_t peer_size = sizeof(peer);
    base::ScopedFD client(HANDLE_EINTR(accept(
        listener.get(), reinterpret_cast<sockaddr*>(&peer), &peer_size)));
    if (!client.is_valid()) {
      if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ECONNABORTED) {
        continue;
      }
      return;
    }
    if (peer_size != sizeof(peer) || peer.sin_family != AF_INET ||
        peer.sin_addr.s_addr != htonl(INADDR_LOOPBACK) ||
        state->active.load(std::memory_order_relaxed) >= kConnectionLimit ||
        !SetSocketOptions(client.get())) {
      continue;
    }

    state->active.fetch_add(1, std::memory_order_relaxed);
    if (!base::ThreadPool::PostTask(
            FROM_HERE, kSocketTaskTraits,
            base::BindOnce(&ServeConnection, std::move(client), state,
                           base::TimeTicks::Now()))) {
      state->active.fetch_sub(1, std::memory_order_relaxed);
      return;
    }
  }
}

}  // namespace

base::ScopedFD StartHostGateway() {
  base::ScopedFD wake_read;
  base::ScopedFD wake_write;
  if (!base::CreatePipe(&wake_read, &wake_write, /*non_blocking=*/true) ||
      !base::ThreadPool::PostTask(
          FROM_HERE, kSocketTaskTraits,
          base::BindOnce(&RunHostGateway, std::move(wake_read)))) {
    return {};
  }
  return wake_write;
}

}  // namespace magican::host
