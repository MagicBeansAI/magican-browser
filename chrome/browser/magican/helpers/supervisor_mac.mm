// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/supervisor.h"

#import <AppKit/AppKit.h>
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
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
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/sys_string_conversions.h"
#include "base/synchronization/waitable_event.h"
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

class LaunchState : public base::RefCountedThreadSafe<LaunchState> {
 public:
  base::WaitableEvent finished;
  std::atomic<pid_t> pid{0};

 private:
  friend class base::RefCountedThreadSafe<LaunchState>;
  ~LaunchState() = default;
};

bool ResultFor(const std::optional<Message>& reply, int id) {
  return reply && reply->kind == Message::Kind::kResult && reply->id == id &&
         reply->payload.empty();
}

bool RunAttempt(base::ScopedFD cancel,
                scoped_refptr<LaunchState> launch_state,
                base::OnceCallback<void(base::FilePath)> launch) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::WILL_BLOCK);
  auto listener = CreateListener();
  if (!listener) {
    return false;
  }
  std::move(launch).Run(listener->socket_path);
  if (!launch_state->finished.TimedWait(kLaunchTimeout)) {
    return false;
  }
  const pid_t pid = launch_state->pid.load();
  if (pid <= 0) {
    return false;
  }

  auto deadline = base::TimeTicks::Now() + kHandshakeTimeout;
  auto peer = AcceptPeer(*listener, pid, cancel.get(), deadline);
  if (!peer.is_valid()) {
    return false;
  }
  // The connection is exclusive. Keep the ownership lock but stop accepting
  // further connections for this launch.
  listener->socket.reset();
  Channel channel(std::move(peer), cancel.get());
  if (!channel.Send({Message::Kind::kRequest, 1, "hello", {}}, deadline) ||
      !ResultFor(channel.Receive(deadline), 1)) {
    return false;
  }
  auto ready = channel.Receive(deadline);
  if (!ready || ready->kind != Message::Kind::kEvent || ready->name != "ready" ||
      !ready->payload.empty()) {
    return false;
  }

  VLOG(1) << "Magican desktop helper is ready";
  const auto started = base::TimeTicks::Now();
  int id = 2;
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
  explicit SupervisorMac(base::FilePath bundle_path)
      : bundle_path_(std::move(bundle_path)) {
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
    base::ScopedFD cancel(pair[0]);
    base::ScopedFD worker_cancel(pair[1]);
    if (fcntl(cancel.get(), F_SETFD, FD_CLOEXEC) != 0 ||
        fcntl(worker_cancel.get(), F_SETFD, FD_CLOEXEC) != 0) {
      Retry(false);
      return;
    }

    cancel_ = std::move(cancel);
    attempt_ = base::MakeRefCounted<LaunchState>();
    auto launch = base::BindPostTaskToCurrentDefault(base::BindOnce(
        &SupervisorMac::Launch, weak_factory_.GetWeakPtr(), attempt_));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
            base::BindOnce(&RunAttempt, std::move(worker_cancel), attempt_,
                           std::move(launch)),
            base::BindOnce(&SupervisorMac::Retry,
                           weak_factory_.GetWeakPtr()))) {
      StopAttempt();
    }
  }

  void Launch(scoped_refptr<LaunchState> attempt, base::FilePath path) {
    if (attempt_ != attempt) {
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
      attempt->finished.Signal();
      return;
    }
    const base::FilePath expected_path = bundle_path_;
    const auto weak = weak_factory_.GetWeakPtr();
    [NSWorkspace.sharedWorkspace
        openApplicationAtURL:expected_url
               configuration:configuration
           completionHandler:^(NSRunningApplication* app, NSError* error) {
             dispatch_async(dispatch_get_main_queue(), ^{
               if (app && !error &&
                   base::apple::NSURLToFilePath(app.bundleURL)
                           .StripTrailingSeparators() == expected_path) {
                 if (weak && weak->attempt_ == attempt) {
                   weak->app_ = app;
                   attempt->pid.store(app.processIdentifier);
                 } else {
                   [app forceTerminate];
                 }
               }
               attempt->finished.Signal();
             });
           }];
  }

  void StopAttempt() {
    cancel_.reset();
    if (attempt_) {
      attempt_->finished.Signal();
      attempt_.reset();
    }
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
  NSRunningApplication* __strong app_ = nil;
  scoped_refptr<LaunchState> attempt_;
  base::ScopedFD cancel_;
  base::OneShotTimer retry_;
  base::TimeDelta backoff_ = kInitialBackoff;
  base::WeakPtrFactory<SupervisorMac> weak_factory_{this};
};

}  // namespace

std::unique_ptr<Supervisor> Supervisor::MaybeStart() {
  if (!base::CommandLine::ForCurrentProcess()->HasSwitch(kEnableHelperSwitch) ||
      !base::apple::AmIBundled()) {
    return nullptr;
  }
  return std::make_unique<SupervisorMac>(base::apple::OuterBundlePath()
                                             .Append("Contents")
                                             .Append("Helpers")
                                             .Append(kHelperBundleName));
}

}  // namespace magican::helpers
