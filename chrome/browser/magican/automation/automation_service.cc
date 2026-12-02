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
#include "build/build_config.h"
#include "chrome/browser/headless/headless_mode_util.h"
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/automation/data_root.h"
#include "chrome/browser/magican/menus/menus_bridge.h"
#include "chrome/browser/magican/overlay/automation_overlay_lane_observer.h"
#include "chrome/common/chrome_paths_internal.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_features.h"

#if BUILDFLAG(IS_POSIX)
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>

#include "base/containers/span.h"
#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "chrome/browser/magican/automation/automation_server.h"
#include "chrome/browser/magican/automation/lane_registry.h"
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

#if BUILDFLAG(IS_POSIX)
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
// and custom data roots), else <data_root>/run/browser.sock.
base::FilePath SocketPath(const base::CommandLine& command_line) {
  if (command_line.HasSwitch(kAutomationSocketSwitch)) {
    return command_line.GetSwitchValuePath(kAutomationSocketSwitch);
  }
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
}

#if BUILDFLAG(IS_POSIX)
// The control token from the pipe kControlTokenFdSwitch names, or
// std::nullopt. The fd is taken (and closed) only when it looks inherited: a
// pipe without close-on-exec, so a wrong number never closes one of the
// browser's own descriptors. Non-blocking: the supervisor writes the token
// before it starts the browser.
std::optional<std::string> ReadControlToken(const base::CommandLine& line) {
  int fd = -1;
  if (!base::StringToInt(line.GetSwitchValueASCII(kControlTokenFdSwitch),
                         &fd) ||
      fd < 3) {
    return std::nullopt;
  }
  struct stat info = {};
  const int fd_flags = fcntl(fd, F_GETFD);
  if (fstat(fd, &info) != 0 || !S_ISFIFO(info.st_mode) || fd_flags < 0 ||
      (fd_flags & FD_CLOEXEC) != 0) {
    return std::nullopt;
  }
  base::ScopedFD pipe(fd);
  const int status_flags = fcntl(fd, F_GETFL);
  if (status_flags < 0 ||
      fcntl(fd, F_SETFL, status_flags | O_NONBLOCK) != 0) {
    return std::nullopt;
  }
  std::string text;
  std::array<char, 128> buffer;
  // 64 hex characters and a newline; anything longer is malformed anyway.
  while (text.size() <= 65) {
    const ssize_t count =
        HANDLE_EINTR(read(fd, buffer.data(), buffer.size()));
    if (count == 0) {
      break;
    }
    if (count < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        break;
      }
      return std::nullopt;
    }
    text.append(base::as_string_view(
        base::span(buffer).first(static_cast<size_t>(count))));
  }
  if (text.ends_with('\n')) {
    text.pop_back();
  }
  if (!LaneRegistry::IsWellFormedControlToken(text)) {
    return std::nullopt;
  }
  return text;
}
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

void MaybeStartFromCommandLine() {
  const base::CommandLine& command_line =
      *base::CommandLine::ForCurrentProcess();
  // Contract v1 §1.1: no socket without the switch; the extension and :3003
  // serve every run then.
  if (!command_line.HasSwitch(switches::kMagicanNativeAutomation) ||
      ServiceSlot()) {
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
  std::optional<std::string> control_token;
  if (command_line.HasSwitch(kControlTokenFdSwitch)) {
    control_token = ReadControlToken(command_line);
    if (!control_token) {
      LOG(ERROR) << "magican automation: --" << kControlTokenFdSwitch
                 << " did not hold a well-formed control token; "
                    "browser.sock stays off";
      return;
    }
  }
#if BUILDFLAG(IS_LINUX)
  // On Linux the peer check can't bind a connection to the process that
  // opened it (peer_verifier_linux.cc), so control authority comes from the
  // per-launch token (X3 r1 C1).
  if (!allow_unverified && !control_token) {
    LOG(ERROR) << "magican automation: verified peers on Linux need --"
               << kControlTokenFdSwitch << "; browser.sock stays off";
    return;
  }
#endif
  std::unique_ptr<PeerVerifier> verifier =
      PeerVerifier::Create(allow_unverified);
  if (!verifier) {
    return;
  }
  auto service = std::make_unique<Service>();
  // Before the socket listens, so no hello can arrive without it.
  if (control_token) {
    service->host.registry().SetControlToken(std::move(*control_token));
  }
  service->server = AutomationServer::Start(socket_path, &service->host,
                                            std::move(verifier));
  if (!service->server) {
    return;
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
    // <data_root>/run: the menus read the desktop's host gateway token there
    // (P1-menus), from the same directory the socket was bound in.
    magican::menus::SetRunDirectory(socket_path.DirName());
  }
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
