// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/automation_service.h"

#include <memory>

#include "base/callback_list.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "build/build_config.h"
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/overlay/automation_overlay_lane_observer.h"
#include "chrome/common/chrome_paths_internal.h"
#include "chrome/common/chrome_switches.h"

#if BUILDFLAG(IS_POSIX)
#include "chrome/browser/magican/automation/automation_server.h"
#include "chrome/browser/magican/automation/peer_verifier.h"
#endif

namespace magican::automation {

namespace {

struct Service {
  BrowserAutomationHost host;
  std::unique_ptr<AutomationOverlayLaneObserver> overlay;
#if BUILDFLAG(IS_POSIX)
  std::unique_ptr<AutomationServer> server;
#endif
  base::CallbackListSubscription on_terminating;
};

std::unique_ptr<Service>& ServiceSlot() {
  static base::NoDestructor<std::unique_ptr<Service>> slot;
  return *slot;
}

void Stop() {
  std::unique_ptr<Service>& service = ServiceSlot();
  if (!service) {
    return;
  }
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
  if (!command_line.HasSwitch(kAutomationSocketSwitch) || ServiceSlot()) {
    return;
  }
  const base::FilePath socket_path =
      command_line.GetSwitchValuePath(kAutomationSocketSwitch);
  if (socket_path.empty() || !socket_path.IsAbsolute()) {
    LOG(ERROR) << "magican automation: --" << kAutomationSocketSwitch
               << " needs an absolute path";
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
  std::unique_ptr<PeerVerifier> verifier =
      PeerVerifier::Create(allow_unverified);
  if (!verifier) {
    return;
  }
  auto service = std::make_unique<Service>();
  service->server = AutomationServer::Start(socket_path, &service->host,
                                            std::move(verifier));
  if (!service->server) {
    return;
  }
  if (command_line.HasSwitch(switches::kMagicanNativeAutomation)) {
    service->overlay =
        std::make_unique<AutomationOverlayLaneObserver>(service->host.registry());
  }
  service->on_terminating =
      browser_shutdown::AddAppTerminatingCallback(base::BindOnce(&Stop));
  ServiceSlot() = std::move(service);
#else
  LOG(ERROR) << "magican automation: unix sockets only";
#endif
}

BrowserAutomationHost* GetBrowserAutomationHost() {
  std::unique_ptr<Service>& service = ServiceSlot();
  return service ? &service->host : nullptr;
}

}  // namespace magican::automation
