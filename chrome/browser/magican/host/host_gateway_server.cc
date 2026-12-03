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
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/path_service.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "base/synchronization/waitable_event.h"
#include "base/task/thread_pool.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/browser/magican/host/app_open_bridge.h"
#include "chrome/browser/magican/host/forward_table.h"
#include "chrome/browser/magican/host/host_gateway_request.h"
#include "chrome/browser/magican/host/host_routes.h"
#include "chrome/browser/magican/host/token_files.h"
#include "chrome/browser/magican/settings/settings_store.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/helpers/desktop_duties.h"
#include "chrome/browser/magican/host/android_observation_route.h"
#include "chrome/browser/magican/host/host_automation_status.h"
#include "chrome/browser/magican/host/host_group2.h"
#include "chrome/browser/magican/host/host_group3.h"
#include "chrome/browser/magican/host/host_group4.h"
#endif

#if BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/host/host_routes_linux.h"
#endif

namespace magican::host {
namespace {

constexpr uint16_t kPublicPort = 3017;
constexpr int kConnectionLimit = 32;
constexpr auto kIoDeadline = base::Seconds(15);
constexpr auto kInitialTokenRetry = base::Seconds(1);
constexpr auto kMaxTokenRetry = base::Seconds(30);
constexpr auto kInitialBindRetry = base::Seconds(1);
constexpr auto kMaxBindRetry = base::Seconds(30);
#if BUILDFLAG(IS_MAC)
constexpr uint16_t kDesktopPort = 3018;
// Tauri's read and write deadlines do not include time spent in its handler.
constexpr auto kResponseStartDeadline = base::Seconds(130);
// SO_NOSIGPIPE on the socket covers every send.
constexpr int kSendFlags = 0;
#else
// Linux has no SO_NOSIGPIPE: ask each send not to raise SIGPIPE.
constexpr int kSendFlags = MSG_NOSIGNAL;
#endif
constexpr base::TaskTraits kSocketTaskTraits{
    base::MayBlock(), base::WithBaseSyncPrimitives(),
    base::TaskPriority::USER_VISIBLE,
    base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN};

struct ServerState : base::RefCountedThreadSafe<ServerState> {
  explicit ServerState(base::ScopedFD wake) : wake(std::move(wake)) {}

  const base::ScopedFD wake;
  std::atomic<int> active{0};

 private:
  friend class base::RefCountedThreadSafe<ServerState>;
  ~ServerState() = default;
};

sockaddr_in Loopback(uint16_t port) {
  sockaddr_in address = {};
#if BUILDFLAG(IS_MAC)
  address.sin_len = sizeof(address);
#endif
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  return address;
}

bool SetSocketOptions(int fd) {
#if BUILDFLAG(IS_MAC)
  constexpr int kEnabled = 1;
  return base::SetNonBlocking(fd) && base::SetCloseOnExec(fd) &&
         setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &kEnabled,
                    sizeof(kEnabled)) == 0;
#else
  return base::SetNonBlocking(fd) && base::SetCloseOnExec(fd);
#endif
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
    const ssize_t n = send(fd, bytes.data(), bytes.size(), kSendFlags);
    if (n > 0) {
      bytes = bytes.subspan(static_cast<size_t>(n));
    } else if (n == 0 ||
               (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
      return false;
    }
  }
  return bytes.empty();
}

settings::RouteSettings LoadRouteSettings() {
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
  const auto document = settings::ReadConfigFile(
      settings::ConfigPathForHome(home, settings::CurrentOsName()));
  if (!document.has_value()) {
    return {};
  }
  return settings::ReadRouteSettings(*document);
}

void SendRouteReply(int fd, int wake, const RouteReply& reply) {
  const auto retry_after =
      reply.retry_after_seconds
          ? base::StrCat({"Retry-After: ",
                          base::NumberToString(*reply.retry_after_seconds),
                          "\r\n"})
          : std::string();
  const auto allow_origin =
      reply.allow_origin
          ? base::StrCat({"Access-Control-Allow-Origin: ", *reply.allow_origin,
                          "\r\nVary: Origin\r\n"})
          : std::string();
  const auto head = base::StrCat(
      {"HTTP/1.1 ", base::NumberToString(reply.status), " ", reply.reason,
       "\r\nContent-Type: application/json\r\n", allow_origin,
       "Content-Length: ", base::NumberToString(reply.body.size()), "\r\n",
       retry_after, "Connection: close\r\n\r\n"});
  const auto deadline = base::TimeTicks::Now() + kIoDeadline;
  if (SendAll(fd, head, wake, deadline)) {
    SendAll(fd, reply.body, wake, deadline);
  }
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

#if BUILDFLAG(IS_MAC)
class HelperResponse : public base::RefCountedThreadSafe<HelperResponse> {
 public:
  void Publish(helpers::DesktopRouteReply response) {
    reply = std::move(response);
    ready.Signal();
  }

  base::WaitableEvent ready;
  helpers::DesktopRouteReply reply{503, {}};

 private:
  friend class base::RefCountedThreadSafe<HelperResponse>;
  ~HelperResponse() = default;
};

void ServeHelperRoute(int fd,
                      int wake,
                      const GatewayRequestHead& head,
                      std::string_view frame) {
  const size_t end = frame.find("\r\n\r\n");
  auto body = end == std::string_view::npos
                  ? std::nullopt
                  : base::JSONReader::ReadDict(frame.substr(end + 4),
                                               base::JSON_PARSE_RFC);
  if (!body) {
    SendError(fd, wake, "400 Bad Request", "invalid desktop JSON request");
    return;
  }
  settings::AssistPolicy policy;
  if (head.path == "/host/contextual-assist/open") {
    auto config = settings::ReadConfigFile(
        settings::ConfigPathForHome(base::GetHomeDir(),
                                    settings::CurrentOsName()));
    auto loaded =
        config.has_value() ? settings::ReadAssistPolicy(*config) : std::nullopt;
    if (!loaded) {
      SendError(fd, wake, "503 Service Unavailable",
                "desktop settings unavailable");
      return;
    }
    policy = std::move(*loaded);
  }
  base::ListValue excluded;
  for (auto& app : policy.excluded_apps) {
    excluded.Append(std::move(app));
  }
  const auto response = base::MakeRefCounted<HelperResponse>();
  if (!helpers::DispatchDesktopHelperRoute(
          head.method, head.path, std::move(*body), policy.enabled, excluded,
          base::BindOnce(&HelperResponse::Publish, response)) ||
      !response->ready.TimedWait(base::Seconds(4))) {
    SendError(fd, wake, "503 Service Unavailable",
              "desktop helper unavailable");
    return;
  }
  auto json = base::WriteJson(response->reply.body);
  if (!json) {
    SendError(fd, wake, "502 Bad Gateway", "invalid desktop helper reply");
    return;
  }
  const auto status = response->reply.status;
  const std::string wire =
      base::StrCat({"HTTP/1.1 ",
                    status == 200   ? "200 OK"
                    : status == 400 ? "400 Bad Request"
                                    : "503 Service Unavailable",
                    "\r\nContent-Type: application/json\r\nContent-Length: ",
                    base::NumberToString(json->size()),
                    "\r\nConnection: close\r\n\r\n", *json});
  SendAll(fd, wire, wake, base::TimeTicks::Now() + kIoDeadline);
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
#endif  // BUILDFLAG(IS_MAC)

#if BUILDFLAG(IS_LINUX)
// Linux: the browser answers every admitted request itself. There is no
// desktop to forward to, so a route without a Linux handler answers 501.
void ServeLinux(int fd, int wake, std::string_view request) {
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
    words = ReadLinuxPermissionWords();
  } else if (head.method == "GET" && (head.path == "/host/runtime/endpoints" ||
                                      head.path == "/host/status" ||
                                      head.path == "/host/presence/status")) {
    settings = LoadRouteSettings();
  }

  std::optional<RouteReply> reply =
      ReplyForAppOpen(head.method, head.path, body, &OpenRegisteredAppPath);
  if (!reply) {
    reply = ReplyForPendingApprovals(head.method, head.path, body,
                                     &ReportRegisteredPendingApprovals);
  }
  if (!reply) {
    reply = ReplyForRoute(head.method, head.path, true, settings, words);
  }
  SendRouteReply(
      fd, wake,
      reply ? *reply : ReplyForLinuxHost(head.method, head.path, body, wake));
}
#endif  // BUILDFLAG(IS_LINUX)

#if BUILDFLAG(IS_MAC)
void ServeChecked(int fd, int wake, std::string_view request) {
  const auto parsed = ParseGatewayRequestHead(request);
  if (!parsed) {
    return;
  }
  const GatewayRequestHead& head = *parsed;
  if (helpers::IsDesktopHelperRoute(head.method, head.path)) {
    ServeHelperRoute(fd, wake, head, request);
    return;
  }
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
  } else if ((head.method == "GET" && (head.path == "/host/runtime/endpoints" ||
                                       head.path == "/host/status" ||
                                       head.path == "/host/presence/status")) ||
             (head.method == "POST" &&
              head.path == "/host/ui/android-observation")) {
    settings = LoadRouteSettings();
  }

  std::optional<RouteReply> reply =
      ReplyForAppOpen(head.method, head.path, body, &OpenRegisteredAppPath);
  if (!reply) {
    reply = ReplyForRoute(head.method, head.path, true, settings, words);
  }
  if (!reply) {
    reply = ReplyForHostGroup2(head.method, head.path, body, wake, fd);
  }
  if (!reply) {
    reply = ReplyForHostGroup3(head.method, head.path, body, wake);
  }
  if (!reply) {
    reply = ReplyForHostGroup4(head.method, head.path, body, wake);
  }
  if (!reply) {
    reply = ReplyForAutomationStatus(head.method, head.path, wake);
  }
  if (!reply && settings) {
    reply =
        ReplyForAndroidObservation(head.method, head.path, request, *settings);
  }
  if (!reply) {
    SendError(fd, wake, "502 Bad Gateway", "browser handler unavailable");
    return;
  }
  SendRouteReply(fd, wake, *reply);
}
#endif  // BUILDFLAG(IS_MAC)

void ServeConnection(base::ScopedFD fd,
                     scoped_refptr<ServerState> state,
                     GatewayTokens tokens,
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
#if BUILDFLAG(IS_MAC)
  bool checked = false;
#endif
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
#if BUILDFLAG(IS_MAC)
      checked = IsCheckedHostRoute(head->method, head->path);
#endif
      admission = AdmitGatewayRequest(*head, tokens.host, tokens.messages);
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
#if BUILDFLAG(IS_LINUX)
  // No forward table on Linux: the checkpoint gate only chooses between the
  // browser and Tauri, and Linux has no Tauri.
  ServeLinux(fd.get(), wake, request);
#else
  if (checked) {
    ServeChecked(fd.get(), wake, request);
    return;
  }
  ForwardRequest(fd.get(), request, wake);
#endif
}

base::ScopedFD BindPublicListener() {
  base::ScopedFD listener = NewSocket();
  const sockaddr_in address = Loopback(kPublicPort);
  constexpr int kEnabled = 1;
  if (!listener.is_valid() ||
      setsockopt(listener.get(), SOL_SOCKET, SO_REUSEADDR, &kEnabled,
                 sizeof(kEnabled)) != 0 ||
      bind(listener.get(), reinterpret_cast<const sockaddr*>(&address),
           sizeof(address)) != 0 ||
      listen(listener.get(), kConnectionLimit) != 0) {
    return {};
  }
  return listener;
}

// True when `wake` fires (the browser is stopping) within `delay`.
bool WokenWithin(int wake, base::TimeDelta delay) {
  pollfd fd{wake, POLLIN, 0};
  const int timeout = static_cast<int>(
      std::min<int64_t>(delay.InMillisecondsRoundedUp(), INT_MAX));
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  return HANDLE_EINTR(poll(&fd, 1, timeout)) != 0;
}

void RunHostGateway(base::ScopedFD wake) {
  const base::FilePath root = ResolveGatewayRuntimeRoot();
  if (!BrowserOwnsHostGateway(root) || Stopping(wake.get())) {
    return;
  }
  // Another process may still hold the port, such as an old Magican Desktop
  // that is quitting after the owner handover (Fable r3-1). Retry with
  // backoff for as long as the browser owns the gateway, so a later quit
  // never leaves :3017 unserved until a restart.
  base::ScopedFD listener;
  auto bind_delay = kInitialBindRetry;
  bool warned_bind = false;
  while (!(listener = BindPublicListener()).is_valid()) {
    PLOG_IF(WARNING, !warned_bind)
        << "Magican host gateway could not bind 127.0.0.1:3017; retrying";
    warned_bind = true;
    if (WokenWithin(wake.get(), bind_delay) || !BrowserOwnsHostGateway(root)) {
      return;
    }
    bind_delay = std::min(bind_delay * 2, kMaxBindRetry);
  }
  auto state = base::MakeRefCounted<ServerState>(std::move(wake));
  // An empty pair allows only token-exempt requests. Each accepted connection
  // receives a snapshot, so an incomplete publish cannot open guarded routes.
  GatewayTokens tokens;
  base::TimeTicks next_publish = base::TimeTicks::Now();
  auto retry_delay = kInitialTokenRetry;
  bool warned_ownership = false;
  while (!Stopping(state->wake.get())) {
    if (!next_publish.is_null() && base::TimeTicks::Now() >= next_publish) {
      if (auto published = PublishGatewayTokens(root)) {
        tokens = std::move(*published);
        next_publish = {};
      } else {
        if (published.error() == TokenPublishError::kOwnershipIgnored) {
          LOG_IF(WARNING, !warned_ownership)
              << "Magican host gateway refuses tokens on a volume that ignores "
                 "ownership";
          warned_ownership = true;
        } else {
          LOG_IF(WARNING, retry_delay == kInitialTokenRetry)
              << "Magican host gateway token publication failed; retrying";
        }
        next_publish = base::TimeTicks::Now() + retry_delay;
        retry_delay = std::min(retry_delay * 2, kMaxTokenRetry);
      }
    }
    if (!WaitFor(listener.get(), POLLIN, state->wake.get(), next_publish)) {
      if (!next_publish.is_null() && base::TimeTicks::Now() >= next_publish) {
        continue;
      }
      return;
    }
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
            base::BindOnce(&ServeConnection, std::move(client), state, tokens,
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
