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
#include "base/task/thread_pool.h"
#include "base/threading/sequence_bound.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/os/login_item_mutation.h"
#include "chrome/browser/magican/settings/settings_document.h"
#endif

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/browser/magican/common/headless_gate.h"
#include "chrome/browser/magican/common/private_run_dir.h"
#include "chrome/browser/magican/settings/settings_server.h"
#include "chrome/browser/magican/settings/settings_store.h"
#endif

namespace magican::settings {

namespace {

#if BUILDFLAG(IS_MAC)
// A bounded read on the Settings owner's worker handles both socket writers
// and changes from Settings. Keep a pending OS approval or a manual removal
// from triggering a new registration every tick.
class LaunchAtLoginWatcher {
 public:
  explicit LaunchAtLoginWatcher(base::FilePath config)
      : config_(std::move(config)) {}

  void Start() {
    if (os::BrowserLoginItemMutation().Availability() !=
        os::OsAvailability::kSupported) {
      return;
    }
    Apply();
    timer_.Start(FROM_HERE, base::Seconds(2), this,
                 &LaunchAtLoginWatcher::Apply);
  }

 private:
  void Apply() {
    const auto document = ReadConfigFile(config_);
    const auto requested =
        document ? ReadLaunchAtLogin(*document) : std::nullopt;
    const auto adoption = os::MacLoginItemAdoptionGeneration();
    if (!ShouldReconcileLaunchAtLogin(requested, applied_,
                                      adoption != applied_adoption_)) {
      return;
    }
    // Give a transient Service Management failure time to settle. A new
    // preference always takes precedence over a pending retry.
    if (requested == attempted_ && adoption == attempted_adoption_ &&
        base::TimeTicks::Now() < retry_at_) {
      return;
    }
    applied_.reset();
    attempted_ = requested;
    attempted_adoption_ = adoption;
    auto result = os::BrowserLoginItemMutation().SetEnabled(*requested);
    if (result.has_value()) {
      applied_ = requested;
      applied_adoption_ = adoption;
    } else {
      retry_at_ = base::TimeTicks::Now() + base::Minutes(1);
      LOG(WARNING) << "Magican Settings could not apply Launch at login";
    }
  }

  const base::FilePath config_;
  std::optional<bool> applied_;
  std::optional<bool> attempted_;
  uint64_t applied_adoption_ = 0;
  uint64_t attempted_adoption_ = 0;
  base::TimeTicks retry_at_;
  base::RepeatingTimer timer_;
};
#endif

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
struct Service {
  std::unique_ptr<SettingsServer> server;
#if BUILDFLAG(IS_MAC)
  base::SequenceBound<LaunchAtLoginWatcher> login_item;
#endif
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
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  return ConfigPathForHome(HomeDir(), CurrentOsName());
#else
  return {};
#endif
}

void MaybeStartSettingsBridge() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (Slot()) {
    return;
  }
  // T5: the user's own browser owns the per-user settings socket.
  if (SkipDesktopSingletonWhenHeadless("settings")) {
    return;
  }
  const auto run = GetPrivateRunDirectory();
  if (!run.has_value() ||
      !OpenPrivateRunDirectory(*run, RunDirMode::kCreate).has_value()) {
    LOG(ERROR) << "magican settings: private run directory unavailable";
    return;
  }
  const auto socket_path = PrivateRunSocketPath(*run, "settings.sock");
  const base::FilePath config_path = SettingsConfigPath();
  if (!socket_path.has_value() || !config_path.IsAbsolute()) {
    LOG(ERROR) << "magican settings: the socket path must be absolute";
    return;
  }
  std::unique_ptr<SettingsServer> server =
      SettingsServer::Start(*socket_path, config_path);
  if (!server) {
    return;
  }
  auto service = std::make_unique<Service>();
  service->server = std::move(server);
#if BUILDFLAG(IS_MAC)
  service->login_item = base::SequenceBound<LaunchAtLoginWatcher>(
      base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock()}),
      config_path);
  service->login_item.AsyncCall(&LaunchAtLoginWatcher::Start);
#endif
  service->on_terminating =
      browser_shutdown::AddAppTerminatingCallback(base::BindOnce(&Stop));
  Slot() = std::move(service);
#endif
}

}  // namespace magican::settings
