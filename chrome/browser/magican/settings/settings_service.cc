// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings/settings_service.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/base_paths.h"
#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/browser/magican/common/headless_gate.h"
#include "chrome/browser/magican/settings/settings_server.h"
#include "chrome/browser/magican/settings/settings_store.h"
#endif

namespace magican::settings {

namespace {

#if BUILDFLAG(IS_MAC)
struct Service {
  std::unique_ptr<SettingsServer> server;
  base::CallbackListSubscription on_terminating;
};

std::unique_ptr<Service>& Slot() {
  static base::NoDestructor<std::unique_ptr<Service>> slot;
  return *slot;
}

void Stop() {
  Slot().reset();
}

base::FilePath HomeDir() {
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  if (std::optional<std::string> home = env->GetVar("HOME");
      home && !home->empty()) {
    return base::FilePath(*home);
  }
  base::FilePath home;
  base::PathService::Get(base::DIR_HOME, &home);
  return home;
}
#endif

}  // namespace

base::FilePath SettingsConfigPath() {
#if BUILDFLAG(IS_MAC)
  return ConfigPathForHome(HomeDir(), "macos");
#else
  return {};
#endif
}

void MaybeStartSettingsBridge() {
#if !BUILDFLAG(IS_MAC)
  return;
#else
  if (Slot()) {
    return;
  }
  // T5: the user's own browser owns the per-user settings socket.
  if (SkipDesktopSingletonWhenHeadless("settings")) {
    return;
  }
  const base::FilePath home = HomeDir();
  if (home.empty()) {
    LOG(ERROR) << "magican settings: no home directory; not listening";
    return;
  }
  const base::FilePath socket_path = SettingsSocketForHome(home, "macos");
  const base::FilePath config_path = SettingsConfigPath();
  if (socket_path.empty() || !socket_path.IsAbsolute() || config_path.empty() ||
      !config_path.IsAbsolute()) {
    LOG(ERROR) << "magican settings: the socket path must be absolute";
    return;
  }
  std::unique_ptr<SettingsServer> server =
      SettingsServer::Start(socket_path, config_path);
  if (!server) {
    return;
  }
  auto service = std::make_unique<Service>();
  service->server = std::move(server);
  service->on_terminating =
      browser_shutdown::AddAppTerminatingCallback(base::BindOnce(&Stop));
  Slot() = std::move(service);
#endif
}

}  // namespace magican::settings
