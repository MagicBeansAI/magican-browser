// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/iroh/pipe_supervisor.h"

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

#include "base/apple/bundle_locations.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/helpers/socket.h"

namespace magican::iroh {
namespace {

constexpr char kHelperId[] = "ai.magicbeans.magican.iroh-helper";
constexpr char kBundle[] = "Magican Iroh Helper.app";
constexpr char kExecutable[] = "magican-iroh-helper";
constexpr base::TimeDelta kStartTimeout = base::Seconds(25);
constexpr base::TimeDelta kStopGrace = base::Seconds(2);
constexpr int kRequestId = 1;

using helpers::Channel;
using helpers::Message;
using WorkerObserver =
    base::RepeatingCallback<void(base::ScopedFD, uint16_t, std::string)>;

bool IsPeerKey(std::string_view value) {
  constexpr std::string_view kPrefix = "did:key:z";
  constexpr std::string_view kBase58 =
      "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
  return value.starts_with(kPrefix) && value.size() == kPrefix.size() + 47 &&
         value.substr(kPrefix.size()).find_first_not_of(kBase58) ==
             std::string_view::npos;
}

std::string ReadError(const std::optional<Message>& reply) {
  if (reply && reply->kind == Message::Kind::kError &&
      reply->id == kRequestId) {
    if (const auto* code = reply->payload.FindString("code");
        code &&
        (*code == "identity_missing" || *code == "identity_unavailable" ||
         *code == "identity_changed" || *code == "peer_unavailable" ||
         *code == "invalid_route")) {
      return *code;
    }
  }
  return "helper_unavailable";
}

base::ScopedFD ReserveLoopback(uint16_t& port) {
  base::ScopedFD fd(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
  if (!fd.is_valid() || fcntl(fd.get(), F_SETFD, FD_CLOEXEC) != 0) {
    return {};
  }
  sockaddr_in address = {};
  address.sin_len = sizeof(address);
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t len = sizeof(address);
  auto* addr = reinterpret_cast<sockaddr*>(&address);
  if (bind(fd.get(), addr, len) != 0 || listen(fd.get(), SOMAXCONN) != 0 ||
      getsockname(fd.get(), addr, &len) != 0 || len != sizeof(address)) {
    return {};
  }
  port = ntohs(address.sin_port);
  return fd;
}

struct HelperSession {
  std::unique_ptr<helpers::Listener> listener;
  base::Process process;
  std::unique_ptr<Channel> channel;

  ~HelperSession() { Close(); }

  void Close() {
    // EOF gracefully closes a pending dial or the active route.
    channel.reset();
    listener.reset();
    if (process.IsValid() &&
        !process.WaitForExitWithTimeout(kStopGrace, nullptr)) {
      process.Terminate(1, /*wait=*/true);
    }
    process.Close();
  }
};

bool StartHelper(HelperSession& helper,
                 int reservation,
                 int cancel_fd,
                 base::TimeTicks deadline) {
  if (helpers::ControlClosed(cancel_fd)) {
    return false;
  }
  helper.listener = helpers::CreateListener("magican-iroh");
  if (!helper.listener) {
    return false;
  }
  const auto executable = base::apple::OuterBundlePath()
                              .Append("Contents")
                              .Append("Helpers")
                              .Append(kBundle)
                              .Append("Contents")
                              .Append("MacOS")
                              .Append(kExecutable);
  if (!executable.IsAbsolute()) {
    return false;
  }
  const std::vector<std::string> args{executable.value(),
                                      helper.listener->socket_path.value(),
                                      base::NumberToString(getpid())};
  helper.process = base::LaunchProcess(args, base::LaunchOptions());
  if (!helper.process.IsValid()) {
    return false;
  }
  auto peer = helpers::AcceptPeer(*helper.listener, helper.process.Pid(),
                                  cancel_fd, deadline, kHelperId);
  if (!peer.is_valid()) {
    return false;
  }
  std::vector<int> descriptors{helper.listener->owner_lock.get()};
  if (reservation >= 0) {
    descriptors.push_back(reservation);
  }
  if (!helpers::ShareHelperDescriptors(peer.get(), descriptors, cancel_fd,
                                       deadline)) {
    return false;
  }
  helper.listener->socket.reset();
  helper.channel = std::make_unique<Channel>(std::move(peer), cancel_fd);
  return true;
}

std::optional<Message> Exchange(HelperSession& helper,
                                std::string method,
                                base::DictValue params,
                                base::TimeTicks deadline) {
  if (!helper.channel->Send({Message::Kind::kRequest, kRequestId,
                             std::move(method), std::move(params)},
                            deadline)) {
    return std::nullopt;
  }
  return helper.channel->Receive(deadline);
}

void RunIdentity(base::ScopedFD cancel,
                 bool provision,
                 PipeSupervisor::IdentityReply completion) {
  HelperSession helper;
  const auto deadline = base::TimeTicks::Now() + kStartTimeout;
  std::optional<Message> reply;
  if (StartHelper(helper, -1, cancel.get(), deadline)) {
    reply = Exchange(helper, provision ? "provisionIdentity" : "getIdentity",
                     {}, deadline);
  }
  std::string peer_key;
  if (reply && reply->kind == Message::Kind::kResult &&
      reply->id == kRequestId) {
    if (const auto* key = reply->payload.FindString("peer_key");
        key && IsPeerKey(*key)) {
      peer_key = *key;
    }
  }
  std::string error = peer_key.empty() ? ReadError(reply) : std::string();
  helper.Close();
  std::move(completion).Run(std::move(peer_key), std::move(error));
}

void RunPipe(base::ScopedFD cancel,
             PipeTarget target,
             WorkerObserver observer) {
  uint16_t port = 0;
  auto reservation = ReserveLoopback(port);
  HelperSession helper;
  const auto deadline = base::TimeTicks::Now() + kStartTimeout;
  if (!reservation.is_valid() ||
      !StartHelper(helper, reservation.get(), cancel.get(), deadline)) {
    helper.Close();
    observer.Run({}, 0, "helper_unavailable");
    return;
  }
  base::ListValue direct;
  for (const auto& address : target.direct) {
    direct.Append(address);
  }
  base::ListValue relays;
  for (const auto& relay : target.relays) {
    relays.Append(relay);
  }
  base::DictValue params;
  params.Set("expected_port", port);
  params.Set("peer_node_id", target.peer_node_id);
  params.Set("paired_local_key", target.paired_local_key);
  params.Set("direct", std::move(direct));
  params.Set("relays", std::move(relays));
  auto reply = Exchange(helper, "openPipe", std::move(params), deadline);
  const auto* pinned =
      reply ? reply->payload.FindString("peer_node_id") : nullptr;
  if (!reply || reply->kind != Message::Kind::kResult ||
      reply->id != kRequestId || !pinned || *pinned != target.peer_node_id) {
    helper.Close();
    observer.Run({}, 0, ReadError(reply));
    return;
  }
  observer.Run(std::move(reservation), port, {});
  // Only EOF is expected after ready. UI cancellation also wakes this read.
  helper.channel->Receive(base::TimeTicks::Max());
  helper.Close();
  observer.Run({}, 0, "pipe_disconnected");
}

}  // namespace

VerifiedPipeLease::VerifiedPipeLease(base::ScopedFD reservation,
                                     GURL effective_origin,
                                     std::string server_id,
                                     std::string peer_node_id,
                                     uint64_t generation)
    : reservation_(std::move(reservation)),
      effective_origin_(std::move(effective_origin)),
      server_id_(std::move(server_id)),
      peer_node_id_(std::move(peer_node_id)),
      generation_(generation) {}

VerifiedPipeLease::~VerifiedPipeLease() = default;

PipeSupervisor::PipeSupervisor() = default;
PipeSupervisor::~PipeSupervisor() {
  ResetRoute();
}

bool PipeSupervisor::StartControl(base::ScopedFD& worker) {
  std::array<int, 2> pair;
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair.data()) != 0) {
    return false;
  }
  base::ScopedFD control(pair[0]);
  worker.reset(pair[1]);
  if (fcntl(control.get(), F_SETFD, FD_CLOEXEC) != 0 ||
      fcntl(worker.get(), F_SETFD, FD_CLOEXEC) != 0) {
    return false;
  }
  control_ = std::move(control);
  return true;
}

void PipeSupervisor::GetIdentity(bool provision, IdentityReply reply) {
  base::ScopedFD worker;
  if (control_.is_valid()) {
    std::move(reply).Run({}, "helper_busy");
    return;
  }
  if (!StartControl(worker)) {
    std::move(reply).Run({}, "helper_unavailable");
    return;
  }
  auto replies = base::SplitOnceCallback(std::move(reply));
  auto completion = base::BindPostTaskToCurrentDefault(
      base::BindOnce(&PipeSupervisor::OnIdentity, weak_factory_.GetWeakPtr(),
                     std::move(replies.first)));
  if (!base::ThreadPool::PostTask(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
          base::BindOnce(&RunIdentity, std::move(worker), provision,
                         std::move(completion)))) {
    control_.reset();
    std::move(replies.second).Run({}, "helper_unavailable");
  }
}

void PipeSupervisor::OnIdentity(IdentityReply reply,
                                std::string peer_key,
                                std::string error) {
  control_.reset();
  std::move(reply).Run(std::move(peer_key), std::move(error));
}

void PipeSupervisor::Open(PipeTarget target, RouteObserver observer) {
  if (control_.is_valid()) {
    observer.Run(nullptr, "helper_busy");
    return;
  }
  if (target.server_id.empty() || !IsPeerKey(target.peer_node_id) ||
      !IsPeerKey(target.paired_local_key) ||
      (target.direct.empty() && target.relays.empty())) {
    observer.Run(nullptr, "invalid_route");
    return;
  }
  base::ScopedFD worker;
  if (!StartControl(worker)) {
    observer.Run(nullptr, "helper_unavailable");
    return;
  }
  static std::atomic_uint64_t next_generation{0};
  generation_ = ++next_generation;
  target_ = std::move(target);
  observer_ = std::move(observer);
  auto completion = base::BindPostTaskToCurrentDefault(base::BindRepeating(
      &PipeSupervisor::OnRouteEvent, weak_factory_.GetWeakPtr()));
  if (!base::ThreadPool::PostTask(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
          base::BindOnce(&RunPipe, std::move(worker), target_,
                         std::move(completion)))) {
    OnRouteEvent({}, 0, "helper_unavailable");
  }
}

void PipeSupervisor::OnRouteEvent(base::ScopedFD reservation,
                                  uint16_t port,
                                  std::string error) {
  if (!reservation.is_valid()) {
    auto observer = std::move(observer_);
    auto retired = lease_;
    ResetRoute();
    observer.Run(nullptr, std::move(error));
    return;
  }
  // Constructed only here, after the audited helper confirmed the pinned dial.
  lease_ = base::WrapRefCounted(new VerifiedPipeLease(
      std::move(reservation),
      GURL(base::StrCat({"http://127.0.0.1:", base::NumberToString(port)})),
      target_.server_id, target_.peer_node_id, generation_));
  auto observer = observer_;
  observer.Run(lease_, {});
}

void PipeSupervisor::ResetRoute() {
  weak_factory_.InvalidateWeakPtrs();
  if (lease_) {
    lease_->live_.store(false);
    lease_.reset();
  }
  observer_.Reset();
  control_.reset();
  target_ = {};
}

void PipeSupervisor::Stop() {
  auto retired = lease_;
  auto observer = std::move(observer_);
  ResetRoute();
  if (retired && observer) {
    observer.Run(nullptr, {});
  }
}

}  // namespace magican::iroh
