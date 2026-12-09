// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/automation_service.h"

#include <stdlib.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/base_paths.h"
#include "base/callback_list.h"
#include "base/command_line.h"
#include "base/environment.h"
#include "base/feature_list.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/headless/headless_mode_util.h"
#include "chrome/browser/lifetime/application_lifetime.h"
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/common/private_run_dir.h"
#else
#include "chrome/browser/magican/automation/data_root.h"
#endif
#include "chrome/browser/magican/common/automation_link.h"
#include "chrome/browser/magican/menus/menus_bridge.h"
#include "chrome/browser/magican/overlay/automation_overlay_lane_observer.h"
#include "chrome/common/chrome_paths_internal.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_features.h"

#if BUILDFLAG(IS_POSIX)
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>

#include "base/files/scoped_file.h"
#include "base/strings/string_number_conversions.h"
#include "chrome/browser/magican/automation/automation_server.h"
#include "chrome/browser/magican/automation/peer_verifier.h"
#endif

namespace magican::automation {

namespace {

struct Service {
  BrowserAutomationHost host;
  std::unique_ptr<AutomationOverlayLaneObserver> overlay;
  base::CallbackListSubscription on_control_connection;
#if BUILDFLAG(IS_POSIX)
  std::unique_ptr<AutomationServer> server;
#endif
  base::CallbackListSubscription on_terminating;
};

std::unique_ptr<Service>& ServiceSlot() {
  static base::NoDestructor<std::unique_ptr<Service>> slot;
  return *slot;
}

#if BUILDFLAG(IS_POSIX) && !BUILDFLAG(IS_MAC) && !BUILDFLAG(IS_LINUX)
// An existing root is resolved to its physical directory, as the daemon
// pins it (pin_existing_runtime_root, workspace.rs:411); a missing one is
// left as it is. realpath(3) directly, like the server's other checks of
// the socket directory (automation_server.cc PrepareDirectory).
base::FilePath CanonicalIfExists(const base::FilePath& path) {
  char* resolved = realpath(path.value().c_str(), nullptr);
  if (!resolved) {
    return path;
  }
  base::FilePath result(resolved);
  free(resolved);
  return result;
}
#endif

// Contract v1 §1.1-1.2: --magican-automation-socket when given (development
// and supervised instances), else browser.sock in the private run directory.
base::FilePath SocketPath(const base::CommandLine& command_line) {
  if (command_line.HasSwitch(kAutomationSocketSwitch)) {
    return command_line.GetSwitchValuePath(kAutomationSocketSwitch);
  }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  const auto run = GetPrivateRunDirectory();
  if (!run.has_value() ||
      !OpenPrivateRunDirectory(*run, RunDirMode::kCreate).has_value()) {
    return {};
  }
  return PrivateRunSocketPath(*run, "browser.sock").value_or(base::FilePath());
#else
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  // $HOME first, as the daemon reads it (default_magician_notes_root,
  // workspace.rs:429); on macOS DIR_HOME is NSHomeDirectory(), which
  // ignores an overridden HOME.
  base::FilePath home;
  if (std::optional<std::string> home_var = env->GetVar("HOME");
      home_var && !home_var->empty()) {
    home = base::FilePath(*home_var);
  } else {
    base::PathService::Get(base::DIR_HOME, &home);
  }
  base::FilePath root =
      DefaultDataRoot(env->GetVar("MAGICIAN_ROOT_DIR"),
                      env->GetVar("MAGICIAN_STORAGE_PATH"), home);
#if BUILDFLAG(IS_POSIX)
  if (!root.empty()) {
    root = CanonicalIfExists(root);
  }
#endif
  return SocketPathIn(root);
#endif
}

#if BUILDFLAG(IS_POSIX)
#if BUILDFLAG(IS_LINUX)
// The supervisor's control channel kControlFdSwitch names, or an invalid fd.
// It is taken only when it looks inherited and right: a connected unix
// stream socket without close-on-exec. That screens out most of the
// browser's own descriptors, not all (some socket pairs lack close-on-exec);
// only the supervisor passes the switch, always as fd 3.
base::ScopedFD TakeSupervisorChannel(const base::CommandLine& line) {
  int fd = -1;
  if (!base::StringToInt(line.GetSwitchValueASCII(kControlFdSwitch), &fd) ||
      fd < 3) {
    return base::ScopedFD();
  }
  struct stat info = {};
  const int fd_flags = fcntl(fd, F_GETFD);
  if (fstat(fd, &info) != 0 || !S_ISSOCK(info.st_mode) || fd_flags < 0 ||
      (fd_flags & FD_CLOEXEC) != 0) {
    return base::ScopedFD();
  }
  // From here the fd is the supervisor's and is closed on every refusal, so
  // the supervisor sees EOF instead of waiting out its hello deadline.
  base::ScopedFD channel(fd);
  sockaddr_storage peer = {};
  socklen_t peer_length = sizeof(peer);
  int type = 0;
  socklen_t type_length = sizeof(type);
  if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &type_length) != 0 ||
      type != SOCK_STREAM ||
      getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &peer_length) != 0 ||
      peer.ss_family != AF_UNIX) {
    return base::ScopedFD();
  }
  return channel;
}
#endif  // BUILDFLAG(IS_LINUX)
#endif

void Stop() {
  std::unique_ptr<Service>& service = ServiceSlot();
  if (!service) {
    return;
  }
  magican::menus::SetRunDirectory(base::FilePath());
#if BUILDFLAG(IS_POSIX)
  // Connections detach from tabs before the host and its registry go.
  service->server.reset();
#endif
  service.reset();
}

}  // namespace

namespace {

// Pending retry of a socket another browser holds. Idle unless one is due.
base::OneShotTimer& RetryTimer() {
  static base::NoDestructor<base::OneShotTimer> timer;
  return *timer;
}

}  // namespace

#if BUILDFLAG(IS_POSIX)
namespace {

// How long the browser waits before retrying a socket another browser holds
// (contract v1 §1.1 as amended 3 Dec): 10 s, then 30 s, then every 60 s.
// Each retry connects to the holder once, and the holder's acceptor logs the
// refused peer, so the probe backs off (Opus r2 L1).
constexpr base::TimeDelta kFirstBusyRetry = base::Seconds(10);
constexpr base::TimeDelta kSecondBusyRetry = base::Seconds(30);
constexpr base::TimeDelta kMaxBusyRetry = base::Seconds(60);

base::TimeDelta NextBusyRetry(base::TimeDelta last) {
  return last < kSecondBusyRetry ? kSecondBusyRetry : kMaxBusyRetry;
}

enum class StartResult { kStarted, kBusy, kFailed };

// Binds `socket_path` and installs the service. `supervisor_channel`, when
// valid, is the headless supervisor's control connection (P5-headless): the
// lane-less control role is then refused on the socket, and the browser
// exits when the channel closes.
StartResult TryStart(const base::FilePath& socket_path,
                     bool allow_unverified,
                     base::ScopedFD supervisor_channel) {
  std::unique_ptr<PeerVerifier> verifier =
      PeerVerifier::Create(allow_unverified);
#if BUILDFLAG(IS_MAC)
  SetAutomationNeedsSignedBuild(!verifier);
#endif
  if (!verifier) {
    return StartResult::kFailed;
  }
  auto service = std::make_unique<Service>();
  // Before the socket listens, so no public control hello is ever admitted.
  if (supervisor_channel.is_valid()) {
    service->host.registry().SetControlOnlyOverSupervisorChannel();
  }
  service->server =
      AutomationServer::Start(socket_path, &service->host, std::move(verifier));
  if (!service->server) {
    return AutomationServer::IsServed(socket_path) ? StartResult::kBusy
                                                   : StartResult::kFailed;
  }
  // No control connection can follow the supervisor's channel, so a browser
  // whose channel closed exits and the supervisor starts a fresh one (Opus
  // r2), rather than idling on the profile with no control.
  if (supervisor_channel.is_valid() &&
      !service->server->AdoptSupervisorChannel(
          std::move(supervisor_channel), base::BindOnce([] {
            LOG(ERROR) << "magican automation: the supervisor's control "
                          "channel closed; exiting";
            // A page's beforeunload can stall this on a headless browser;
            // the supervisor's TERM-then-KILL fallback bounds that.
            chrome::AttemptExit();
          }))) {
    LOG(ERROR) << "magican automation: the supervisor's control channel "
                  "did not start; browser.sock stays off";
    return StartResult::kFailed;
  }
  // A headless browser (P5-headless b, the server form) has no window to
  // show: no lane overlay and no menus. The socket, the lanes, their policy
  // and the Wheel controller (quiet native input) are the desktop's; with no
  // user at the browser, nothing ever takes the wheel back.
  const bool headless = IsHeadlessBrowser();
  if (!headless) {
    service->overlay = std::make_unique<AutomationOverlayLaneObserver>(
        service->host.registry(),
        base::BindRepeating(
            [](BrowserAutomationHost* host, TabKey tab, std::string_view lane,
               std::string_view execution_id, ExecutionControlAction action) {
              return host->RequestExecutionControl(
                  lane, execution_id, ExecutionControlActionName(action), tab);
            },
            base::Unretained(&service->host)));
    service->on_control_connection =
        service->host.AddControlConnectionObserver(base::BindRepeating(
            &AutomationOverlayLaneObserver::SetControlConnectionAvailable,
            base::Unretained(service->overlay.get())));
    service->overlay->SetControlConnectionAvailable(
        service->host.HasControlConnection());
  }
  service->on_terminating =
      browser_shutdown::AddAppTerminatingCallback(base::BindOnce(&Stop));
  ServiceSlot() = std::move(service);
  if (base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3)) {
    ServiceSlot()->host.StartWheel();
  }
  if (!headless) {
    // <data_root>/run holds browser.sock. The host token is read from the
    // gateway root's run directory, which is this directory when the env
    // vars are set or both sides use ~/MagicianNotes.
    magican::menus::SetRunDirectory(socket_path.DirName());
  }
  return StartResult::kStarted;
}

void ScheduleBusyRetry(const base::FilePath& socket_path,
                       bool allow_unverified,
                       base::TimeDelta delay);

void RetryBusyStart(const base::FilePath& socket_path,
                    bool allow_unverified,
                    base::TimeDelta delay) {
  if (ServiceSlot()) {
    return;
  }
  // Probe first, so a still-held socket costs one connect and no log line
  // here; Start() would log "another browser serves" each time.
  if (AutomationServer::IsServed(socket_path) ||
      TryStart(socket_path, allow_unverified, base::ScopedFD()) ==
          StartResult::kBusy) {
    ScheduleBusyRetry(socket_path, allow_unverified, NextBusyRetry(delay));
    return;
  }
  if (ServiceSlot()) {
    LOG(WARNING) << "magican automation: took over " << socket_path
                 << " after the other browser exited";
  }
}

void ScheduleBusyRetry(const base::FilePath& socket_path,
                       bool allow_unverified,
                       base::TimeDelta delay) {
  static base::NoDestructor<base::CallbackListSubscription> on_terminating;
  if (!*on_terminating) {
    // Stop retrying once the app terminates; Stop() handles a live service.
    *on_terminating = browser_shutdown::AddAppTerminatingCallback(
        base::BindOnce([] { RetryTimer().Stop(); }));
  }
  RetryTimer().Start(
      FROM_HERE, delay,
      base::BindOnce(&RetryBusyStart, socket_path, allow_unverified, delay));
}

}  // namespace
#endif  // BUILDFLAG(IS_POSIX)

void MaybeStartFromCommandLine() {
  const base::CommandLine& command_line =
      *base::CommandLine::ForCurrentProcess();
  // Contract v1 §1.1: no socket while native automation is off (the
  // kMagicanNativeAutomation kill switch); the extension and :3003 serve
  // every run then.
  if (!base::FeatureList::IsEnabled(
          chrome::features::kMagicanNativeAutomation) ||
      ServiceSlot() || RetryTimer().IsRunning()) {
    return;
  }
  // The implicit browser.sock is per user, not per profile,
  // and the first binder wins. Test binaries, scratch profiles and
  // third-party-driven or headless launches must not take it from the
  // user's browser; they serve only on an explicit --magican-automation-socket
  // (default_socket_policy.h). The headless supervisor always passes one
  // (P5-headless), so the skip rules never block a supervised server.
  if (!ShouldBindAutomationSocket(command_line, UsingDefaultUserDataDir())) {
    return;
  }
  const base::FilePath socket_path = SocketPath(command_line);
  if (socket_path.empty() || !socket_path.IsAbsolute()) {
    LOG(ERROR) << "magican automation: the socket path must be absolute; "
                  "pass --"
               << kAutomationSocketSwitch << " or set the data root";
    return;
  }
#if BUILDFLAG(IS_POSIX)
  bool allow_unverified = false;
#if !defined(OFFICIAL_BUILD)
  allow_unverified = command_line.HasSwitch(kAllowUnverifiedPeersSwitch);
  // Like upstream's remote debugging (remote_debugging_server.cc:349), the
  // escape never applies to the user's real profile: otherwise any process
  // of the user could relaunch a non-official build on it with the escape
  // and drive every logged-in tab, the escalation option B closes.
  if (allow_unverified &&
      chrome::IsUsingDefaultDataDirectory().value_or(true)) {
    LOG(ERROR) << "magican automation: --" << kAllowUnverifiedPeersSwitch
               << " is ignored on the default user data directory; pass "
                  "--user-data-dir";
    allow_unverified = false;
  }
#endif
  base::ScopedFD supervisor_channel;
#if !BUILDFLAG(IS_LINUX)
  // Elsewhere the channel would hand the control role to whoever launched
  // the browser, past the code-signing check (self r1 C2): refuse it.
  if (command_line.HasSwitch(kControlFdSwitch)) {
    LOG(ERROR) << "magican automation: --" << kControlFdSwitch
               << " is Linux only; browser.sock stays off";
    return;
  }
#else
  if (command_line.HasSwitch(kControlFdSwitch)) {
    supervisor_channel = TakeSupervisorChannel(command_line);
    if (!supervisor_channel.is_valid()) {
      LOG(ERROR) << "magican automation: --" << kControlFdSwitch
                 << " is not an inherited, connected unix stream socket; "
                    "browser.sock stays off";
      return;
    }
  }
  // On Linux the peer check can't bind a connection to the process that
  // opened it (peer_verifier_linux.cc), so the control role comes only over
  // the supervisor's channel (X3 r1 C1, Opus r1 A).
  if (!allow_unverified && !supervisor_channel.is_valid()) {
    LOG(ERROR) << "magican automation: verified peers on Linux need --"
               << kControlFdSwitch << "; browser.sock stays off";
    return;
  }
#endif
  const bool supervised = supervisor_channel.is_valid();
  if (TryStart(socket_path, allow_unverified, std::move(supervisor_channel)) !=
      StartResult::kBusy) {
    return;
  }
  if (supervised) {
    // The channel is closed with the failed start, so the supervisor sees
    // EOF and decides; a supervised browser never waits on a socket.
    LOG(ERROR) << "magican automation: " << socket_path
               << " is held by another process; browser.sock stays off";
    return;
  }
  LOG(WARNING) << "magican automation: " << socket_path
               << " is held by another browser; retrying after "
               << kFirstBusyRetry.InSeconds() << " s, backing off to "
               << kMaxBusyRetry.InSeconds() << " s";
  ScheduleBusyRetry(socket_path, allow_unverified, kFirstBusyRetry);
#else
  LOG(ERROR) << "magican automation: unix sockets only";
#endif
}

bool IsHeadlessBrowser() {
  return headless::IsHeadlessMode();
}

BrowserAutomationHost* GetBrowserAutomationHost() {
  std::unique_ptr<Service>& service = ServiceSlot();
  return service ? &service->host : nullptr;
}

base::ScopedFD OpenPrivateEndpoint(InternalRole role) {
#if BUILDFLAG(IS_POSIX)
  std::unique_ptr<Service>& service = ServiceSlot();
  if (service && service->server) {
    return service->server->OpenPrivateEndpoint(role);
  }
#endif
  return base::ScopedFD();
}

}  // namespace magican::automation
