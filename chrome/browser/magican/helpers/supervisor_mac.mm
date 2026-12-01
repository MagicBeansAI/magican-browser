// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/supervisor.h"

#import <AppKit/AppKit.h>
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/apple/bundle_locations.h"
#include "base/apple/foundation_util.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/memory/weak_ptr.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/task/thread_pool.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/helpers/socket.h"
#include "chrome/browser/magican/helpers/wire.h"

namespace magican::helpers {

namespace {

constexpr base::TimeDelta kLaunchTimeout = base::Seconds(10);
constexpr base::TimeDelta kPingInterval = base::Seconds(10);
constexpr base::TimeDelta kPingTimeout = base::Seconds(3);
constexpr base::TimeDelta kStableRun = base::Seconds(30);
constexpr base::TimeDelta kInitialBackoff = base::Seconds(1);
constexpr base::TimeDelta kMaxBackoff = base::Seconds(30);

bool ResultFor(const std::optional<Message>& reply, int id) {
  return reply && reply->kind == Message::Kind::kResult && reply->id == id &&
         reply->payload.empty();
}

bool RunAttempt(
    base::ScopedFD control,
    base::DictValue checkpoint_surface,
    base::OnceCallback<void(base::FilePath, base::TimeTicks)> launch) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::WILL_BLOCK);
  auto listener = CreateListener();
  if (!listener) {
    return false;
  }
  const auto launch_deadline = base::TimeTicks::Now() + kLaunchTimeout;
  std::move(launch).Run(listener->socket_path, launch_deadline);
  const pid_t pid = WaitForLaunchPid(control.get(), launch_deadline);
  if (pid <= 0) {
    return false;
  }

  auto deadline = base::TimeTicks::Now() + kHandshakeTimeout;
  auto peer = AcceptPeer(*listener, pid, control.get(), deadline);
  if (!peer.is_valid()) {
    return false;
  }
  // The connection is exclusive. Keep the ownership lock but stop accepting
  // further connections for this launch.
  listener->socket.reset();
  Channel channel(std::move(peer), control.get());
  if (!channel.Send({Message::Kind::kRequest, 1, "hello", {}}, deadline) ||
      !ResultFor(channel.Receive(deadline), 1)) {
    return false;
  }
  auto ready = channel.Receive(deadline);
  if (!ready || ready->kind != Message::Kind::kEvent ||
      ready->name != "ready" || !ready->payload.empty()) {
    return false;
  }

  VLOG(1) << "Magican desktop helper is ready";
  const auto started = base::TimeTicks::Now();
  int id = 2;
  if (!checkpoint_surface.empty()) {
    deadline = base::TimeTicks::Now() + kPingTimeout;
    if (!channel.Send({Message::Kind::kRequest, id, "surface.acquire",
                       std::move(checkpoint_surface)},
                      deadline)) {
      return false;
    }
    auto result = channel.Receive(deadline);
    if (!result || result->id != id ||
        (result->kind != Message::Kind::kResult &&
         result->kind != Message::Kind::kError)) {
      return false;
    }
    if (result->kind == Message::Kind::kError) {
      const std::string* code = result->payload.FindString("code");
      LOG(WARNING) << "Magican desktop checkpoint window refused: "
                   << (code ? *code : "invalid_reply");
    }
    ++id;
  }

  while (channel.IdleFor(kPingInterval)) {
    deadline = base::TimeTicks::Now() + kPingTimeout;
    if (!channel.Send({Message::Kind::kRequest, id, "ping", {}}, deadline) ||
        !ResultFor(channel.Receive(deadline), id)) {
      break;
    }
    id = id == std::numeric_limits<int>::max() ? 2 : id + 1;
  }
  return base::TimeTicks::Now() - started >= kStableRun;
}

class SupervisorMac final : public Supervisor {
 public:
  SupervisorMac(base::FilePath bundle_path, base::DictValue checkpoint_surface)
      : bundle_path_(std::move(bundle_path)),
        checkpoint_surface_(std::move(checkpoint_surface)) {
    Start();
  }

  ~SupervisorMac() override {
    weak_factory_.InvalidateWeakPtrs();
    retry_.Stop();
    StopAttempt();
  }

 private:
  void Start() {
    std::array<int, 2> pair;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair.data()) != 0) {
      Retry(false);
      return;
    }
    base::ScopedFD control(pair[0]);
    base::ScopedFD worker_control(pair[1]);
    const int on = 1;
    if (fcntl(control.get(), F_SETFD, FD_CLOEXEC) != 0 ||
        fcntl(worker_control.get(), F_SETFD, FD_CLOEXEC) != 0 ||
        setsockopt(control.get(), SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on)) !=
            0) {
      Retry(false);
      return;
    }

    control_ = std::move(control);
    auto launch = base::BindPostTaskToCurrentDefault(base::BindOnce(
        &SupervisorMac::Launch, weak_factory_.GetWeakPtr(), ++attempt_));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(),
             base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
            base::BindOnce(&RunAttempt, std::move(worker_control),
                           checkpoint_surface_.Clone(), std::move(launch)),
            base::BindOnce(&SupervisorMac::Retry,
                           weak_factory_.GetWeakPtr()))) {
      StopAttempt();
    }
  }

  void Launch(uint64_t attempt, base::FilePath path, base::TimeTicks deadline) {
    if (attempt_ != attempt || !control_.is_valid() ||
        base::TimeTicks::Now() >= deadline) {
      return;
    }
    NSWorkspaceOpenConfiguration* configuration =
        [NSWorkspaceOpenConfiguration configuration];
    configuration.activates = NO;
    configuration.addsToRecentItems = NO;
    configuration.allowsRunningApplicationSubstitution = NO;
    configuration.createsNewApplicationInstance = YES;
    configuration.promptsUserIfNeeded = NO;
    configuration.arguments = @[
      base::SysUTF8ToNSString(
          base::StrCat({"--", kSocketSwitch, "=", path.value()})),
      base::SysUTF8ToNSString(base::StrCat(
          {"--", kBrowserPidSwitch, "=", base::NumberToString(getpid())})),
    ];
    NSURL* expected_url = base::apple::FilePathToNSURL(bundle_path_);
    if (!expected_url) {
      control_.reset();
      return;
    }
    const base::FilePath expected_path = bundle_path_;
    const auto weak = weak_factory_.GetWeakPtr();
    [NSWorkspace.sharedWorkspace
        openApplicationAtURL:expected_url
               configuration:configuration
           completionHandler:^(NSRunningApplication* app, NSError* error) {
             dispatch_async(dispatch_get_main_queue(), ^{
               const bool launched =
                   app && !error &&
                   base::apple::NSURLToFilePath(app.bundleURL)
                           .StripTrailingSeparators() == expected_path;
               if (weak && weak->attempt_ == attempt &&
                   weak->control_.is_valid()) {
                 weak->OnLaunched(launched ? app : nil);
               } else if (launched) {
                 [app forceTerminate];
               }
             });
           }];
  }

  void OnLaunched(NSRunningApplication* app) {
    app_ = app;
    const pid_t pid = app.processIdentifier;
    if (pid <= 0 ||
        HANDLE_EINTR(send(control_.get(), &pid, sizeof(pid), MSG_DONTWAIT)) !=
            static_cast<ssize_t>(sizeof(pid))) {
      control_.reset();
    }
  }

  void StopAttempt() {
    control_.reset();
    if (app_) {
      // This object is returned by our exact, non-substituting launch.
      [app_ forceTerminate];
      app_ = nil;
    }
  }

  void Retry(bool stable) {
    StopAttempt();
    if (stable) {
      backoff_ = kInitialBackoff;
    }
    retry_.Start(FROM_HERE, backoff_, this, &SupervisorMac::Start);
    backoff_ = std::min(kMaxBackoff, backoff_ * 2);
  }

  const base::FilePath bundle_path_;
  const base::DictValue checkpoint_surface_;
  NSRunningApplication* __strong app_ = nil;
  uint64_t attempt_ = 0;
  base::ScopedFD control_;
  base::OneShotTimer retry_;
  base::TimeDelta backoff_ = kInitialBackoff;
  base::WeakPtrFactory<SupervisorMac> weak_factory_{this};
};

}  // namespace

std::unique_ptr<Supervisor> Supervisor::MaybeStart() {
  const auto& command_line = *base::CommandLine::ForCurrentProcess();
  if (!command_line.HasSwitch(kEnableHelperSwitch) ||
      !base::apple::AmIBundled()) {
    return nullptr;
  }

  base::DictValue checkpoint_surface;
  const auto label = command_line.GetSwitchValueASCII(kSurfaceSwitch);
  if (!label.empty()) {
    checkpoint_surface.Set("label", label);
    checkpoint_surface.Set("lease", "checkpoint");
    if (label == "draw-overlay") {
      checkpoint_surface.Set("owner", "tutor");
    }
    if (label == "notch-attention") {
      checkpoint_surface.Set("server_origin", command_line.GetSwitchValueASCII(
                                                  kHelperServerOriginSwitch));
      checkpoint_surface.Set("attention_url", command_line.GetSwitchValueASCII(
                                                  kHelperAttentionURLSwitch));
    }
  }
  return std::make_unique<SupervisorMac>(base::apple::OuterBundlePath()
                                             .Append("Contents")
                                             .Append("Helpers")
                                             .Append(kHelperBundleName),
                                         std::move(checkpoint_surface));
}

}  // namespace magican::helpers
