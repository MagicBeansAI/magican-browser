// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/host_relay_service.h"

#include <fcntl.h>
#include <unistd.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/callback_list.h"
#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/posix/eintr_wrapper.h"
#include "base/task/thread_pool.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/threading/thread.h"
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/browser/magican/common/headless_gate.h"
#include "chrome/browser/magican/common/private_run_dir.h"
#include "chrome/browser/magican/runtime/container_create.h"
#include "chrome/browser/magican/runtime/container_runtime.h"
#include "chrome/browser/magican/runtime/host_relay_session.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "chrome/browser/magican/runtime/runtime_facts.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/setup_plan.h"

namespace magican::runtime {
namespace {

// monitor()'s condition (container_host_relay.rs:175-177): the gateway is
// on, the stack is managed and the engine is local. The browser also needs
// the owner marker, a container placement (not the native install) and a
// magician.toml, without which Tauri has no runtime yet. Blocking.
std::optional<RelayTarget> CurrentRelayTarget() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const RuntimeFacts facts = ReadRuntimeFacts();
  if (!facts.config_file_exists || facts.placement() != Placement::kContainer ||
      !facts.config.host_gateway_enabled ||
      !BrowserOwnsRuntimeLifecycle(SupportDirectory(facts.home))) {
    return std::nullopt;
  }
  const ContainerTool tool = DetectContainerTool();
  base::FilePath program = ResolveToolProgram(tool);
  if (program.empty()) {
    return std::nullopt;
  }
  // X1 r1 I1: the gateway owner publishes its host token under
  // runtime_root_dir(), as Desktop's relay finds it
  // (host_gateway_auth.rs:45-48,228-230).
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  base::FilePath runtime_root = RuntimeRootDir(
      [&env](std::string_view key) { return env->GetVar(std::string(key)); },
      facts.config, facts.home, SupportDirectory(facts.home));
  return RelayTarget(std::move(program), facts.config.container_name,
                     std::move(runtime_root));
}

void RelayMain(base::ScopedFD wake_read) {
  // Held for as long as the loop runs. It is closed, and so released, when
  // the loop returns at stop.
  base::ScopedFD relay_lock;
  {
    base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
    // D3: Tauri skips its relay when it is not the owner, and the browser
    // runs one only when it is. The marker changes only with both apps
    // stopped (runbook), so a browser that is not the owner never relays.
    const base::FilePath support = SupportDirectory(HomeDirectory());
    // P2-02 slice 4b self r1 I1: once per browser start, before the owner
    // check, the API-key env-files a browser that quit or died during a
    // container create left, however young, and a retry on the thread pool
    // while another process holds the lease (X1 r2 I3). Only this browser
    // writes them, so this runs whoever the marker names
    // (container_create.h).
    const auto run = GetPrivateRunDirectory().value_or(base::FilePath());
    SweepStaleContainerEnvFilesAtStartup(run);
    const bool owner = BrowserOwnsRuntimeLifecycle(support);
    // Self r1 m3: the marker is per user, so every browser process of the
    // user would pass it. Only the one that takes the lock relays; the
    // others stay idle until stop, as a browser that is not the owner does.
    const RunLockResult lock =
        owner ? TakeHostRelayLock(run, &relay_lock) : RunLockResult::kRefused;
    if (!ShouldRelay(owner, lock)) {
      // Self r2 n3: an owner that cannot take the lock says why, once.
      if (owner) {
        VLOG(1) << "magican relay: not relaying, lock "
                << (lock == RunLockResult::kHeldElsewhere
                        ? "held by another browser process"
                        : "refused");
      }
      return;
    }
  }
  RunHostRelayLoop(wake_read.get(), base::BindRepeating(&CurrentRelayTarget));
}

// Joins the relay thread off the UI thread, which may not join.
void DeleteThreadSoon(std::unique_ptr<base::Thread> thread) {
  if (!thread) {
    return;
  }
  base::ThreadPool::CreateSequencedTaskRunner(
      {base::MayBlock(), base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN,
       base::WithBaseSyncPrimitives(), base::TaskPriority::BEST_EFFORT})
      ->DeleteSoon(FROM_HERE, std::move(thread));
}

// The relay thread and its wake pipe, as G2's SettingsServer
// (settings_server.cc:281-371).
class HostRelay {
 public:
  static std::unique_ptr<HostRelay> Start();

  HostRelay(const HostRelay&) = delete;
  HostRelay& operator=(const HostRelay&) = delete;

  ~HostRelay() {
    // A byte in the pipe ends every poll() in the loop. The session then
    // closes the exec's stdin and kills it, on the relay thread.
    if (wake_write_.is_valid()) {
      const char byte = 0;
      const ssize_t wrote = HANDLE_EINTR(write(wake_write_.get(), &byte, 1));
      (void)wrote;
    }
    // Closing wake_write_ after this is a second wake (POLLHUP).
    DeleteThreadSoon(std::move(thread_));
  }

 private:
  HostRelay() = default;

  std::unique_ptr<base::Thread> thread_;
  base::ScopedFD wake_write_;
};

std::unique_ptr<HostRelay> HostRelay::Start() {
  int pipe_fds[2] = {-1, -1};
  if (pipe(pipe_fds) != 0) {
    PLOG(ERROR) << "magican relay: wake pipe";
    return nullptr;
  }
  base::ScopedFD wake_read(pipe_fds[0]);
  // make_unique cannot call the private constructor.
  std::unique_ptr<HostRelay> relay(new HostRelay());
  relay->wake_write_.reset(pipe_fds[1]);
  fcntl(relay->wake_write_.get(), F_SETFD, FD_CLOEXEC);
  fcntl(wake_read.get(), F_SETFD, FD_CLOEXEC);
  relay->thread_ = std::make_unique<base::Thread>("MagicanHostRelay");
  if (!relay->thread_->Start()) {
    relay->thread_.reset();
    relay->wake_write_.reset();
    return nullptr;
  }
  relay->thread_->task_runner()->PostTask(
      FROM_HERE, base::BindOnce(&RelayMain, std::move(wake_read)));
  return relay;
}

struct Service {
  std::unique_ptr<HostRelay> relay;
  base::CallbackListSubscription on_terminating;
};

std::unique_ptr<Service>& Slot() {
  static base::NoDestructor<std::unique_ptr<Service>> slot;
  return *slot;
}

void Stop() {
  Slot().reset();
}

}  // namespace

void MaybeStartHostRelay() {
  if (Slot()) {
    return;
  }
  // T5: the per-user relay lock and the runtime lifecycle belong to the
  // user's own browser.
  if (SkipDesktopSingletonWhenHeadless("host relay")) {
    return;
  }
  std::unique_ptr<HostRelay> relay = HostRelay::Start();
  if (!relay) {
    return;
  }
  auto service = std::make_unique<Service>();
  service->relay = std::move(relay);
  service->on_terminating =
      browser_shutdown::AddAppTerminatingCallback(base::BindOnce(&Stop));
  Slot() = std::move(service);
}

}  // namespace magican::runtime
