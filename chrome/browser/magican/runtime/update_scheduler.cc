// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/update_scheduler.h"

#include <algorithm>
#include <utility>

#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/no_destructor.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "chrome/browser/magican/runtime/app_update_service.h"
#include "chrome/browser/magican/runtime/lifecycle_commands.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "chrome/browser/magican/runtime/runtime_lifecycle_service.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/common/magican_features.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"

namespace magican::runtime {
namespace {

constexpr auto kFirstCheck = base::Seconds(30);
constexpr auto kCheckInterval = base::Hours(6);

std::optional<settings::UpdatePreferences> ReadPreferences() {
  const auto home = HomeDirectory();
  if (home.empty()) {
    return std::nullopt;
  }
  const auto config =
      settings::ReadConfigFile(settings::ConfigPathForHome(home, "macos"));
  if (!config) {
    return std::nullopt;
  }
  auto preferences = settings::ReadUpdatePreferences(*config);
  const auto runtime = ParseRuntimeConfigStrictly(*config);
  if (preferences && preferences->auto_update_container &&
      (!runtime || runtime->expose_lan ||
       !BrowserOwnsRuntimeLifecycle(SupportDirectory(home)))) {
    preferences->auto_update_container = false;
  }
  return preferences;
}

std::optional<ContainerUpdateOffer> ReadContainerOffer(
    const base::DictValue& result) {
  const auto* row = result.FindDict("container_update");
  if (!row) {
    return std::nullopt;
  }
  const auto* image = row->FindString("image");
  const auto* current = row->FindString("current_digest");
  const auto* remote = row->FindString("remote_digest");
  if (!image || image->empty() || !current || !IsSha256Digest(*current) ||
      !remote || !IsSha256Digest(*remote) || *current == *remote) {
    return std::nullopt;
  }
  return ContainerUpdateOffer{*image, *current, *remote};
}

}  // namespace

UpdateScheduler& UpdateScheduler::Get() {
  static base::NoDestructor<UpdateScheduler> scheduler;
  return *scheduler;
}

UpdateScheduler::UpdateScheduler() = default;
UpdateScheduler::~UpdateScheduler() = default;

void UpdateScheduler::Start(Factory factory, ContainerApply container_apply) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (state_.enabled || !factory ||
      !base::FeatureList::IsEnabled(chrome::features::kMagicanSelfUpdate)) {
    return;
  }
  factory_ = std::move(factory);
  container_apply_ = std::move(container_apply);
  state_.enabled = true;
  timer_.Start(FROM_HERE, kFirstCheck, this, &UpdateScheduler::OnTimer);
  Publish();
}

void UpdateScheduler::Stop() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  timer_.Stop();
  weak_factory_.InvalidateWeakPtrs();
  state_.enabled = false;
  factory_.reset();
  container_apply_.Reset();
}

const UpdateTrayState& UpdateScheduler::state() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return state_;
}

base::CallbackListSubscription UpdateScheduler::Observe(
    base::RepeatingClosure observer) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return observers_.Add(std::move(observer));
}

void UpdateScheduler::OnTimer() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  timer_.Start(FROM_HERE, kCheckInterval, this, &UpdateScheduler::OnTimer);
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock()}, base::BindOnce(&ReadPreferences),
      base::BindOnce(
          [](base::WeakPtr<UpdateScheduler> self,
             std::optional<settings::UpdatePreferences> preferences) {
            if (self && preferences && preferences->auto_check) {
              self->Check(preferences->auto_update_container);
            }
          },
          weak_factory_.GetWeakPtr()));
}

bool UpdateScheduler::Busy() const {
  return state_.app == AppUpdateStatus::kChecking ||
         state_.app == AppUpdateStatus::kDownloading ||
         state_.backend == BackendUpdateStatus::kApplying;
}

GURL UpdateScheduler::ClickApp(uint64_t revision) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!state_.enabled || revision != state_.revision || Busy()) {
    return {};
  }
  switch (state_.app) {
    case AppUpdateStatus::kAvailable:
    case AppUpdateStatus::kRestart:
      ApplyApp();
      break;
    case AppUpdateStatus::kManualDownload:
      return manual_download_;
    case AppUpdateStatus::kIdle:
    case AppUpdateStatus::kCurrent:
    case AppUpdateStatus::kFailed:
      Check(/*auto_update_container=*/false);
      break;
    case AppUpdateStatus::kChecking:
    case AppUpdateStatus::kDownloading:
      break;
  }
  return {};
}

void UpdateScheduler::ClickBackend(uint64_t revision) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (state_.enabled && revision == state_.revision && !Busy()) {
    ApplyContainer(ContainerUpdateSource::kManual);
  }
}

void UpdateScheduler::Check(bool auto_update_container) {
  if (!state_.enabled || Busy() || state_.app == AppUpdateStatus::kRestart) {
    return;
  }
  state_.app = AppUpdateStatus::kChecking;
  state_.version.clear();
  manual_download_ = GURL();
  Publish();
  RuntimeLifecycleService::GetInstance().Run(
      LifecycleCommand::kCheckForUpdates, factory_, {},
      base::BindOnce(
          [](base::WeakPtr<UpdateScheduler> self, bool auto_update_container,
             RuntimeLifecycleService::Reply reply) {
            if (self) {
              self->OnChecked(
                  auto_update_container,
                  reply.result ? std::move(*reply.result) : base::Value());
            }
          },
          weak_factory_.GetWeakPtr(), auto_update_container));
}

void UpdateScheduler::OnChecked(bool auto_update_container,
                                base::Value result) {
  const auto* row = result.GetIfDict();
  state_.app = AppUpdateStatus::kIdle;
  if (row) {
    const auto* version = row->FindString("app_update_version");
    if (version && !version->empty()) {
      state_.version = *version;
      state_.app = AppUpdateStatus::kAvailable;
    } else if (row->FindString("app_update_error")) {
      state_.app = AppUpdateStatus::kFailed;
    } else if (row->FindBool("app_feed_checked") == true) {
      state_.app = AppUpdateStatus::kCurrent;
    }
  }
  if (AppUpdateService::Get().RestartPending()) {
    state_.app = AppUpdateStatus::kRestart;
  }
  container_offer_ = row ? ReadContainerOffer(*row) : std::nullopt;
  state_.backend = BackendUpdateStatus::kUnavailable;
  if (container_offer_) {
    state_.backend = BackendUpdateStatus::kAvailable;
  } else if (row && row->FindBool("container_digest_checked") == true) {
    state_.backend = BackendUpdateStatus::kCurrent;
  }
  Publish();
  if (auto_update_container && state_.app != AppUpdateStatus::kRestart) {
    ApplyContainer(ContainerUpdateSource::kScheduled);
  }
}

void UpdateScheduler::ApplyApp() {
  std::string expected_version;
  if (state_.app == AppUpdateStatus::kAvailable) {
    expected_version = state_.version;
  }
  state_.app = AppUpdateStatus::kDownloading;
  state_.download_percent = -1;
  Publish();
  auto& updater = AppUpdateService::Get();
  updater.Apply(factory_,
                base::BindRepeating(&UpdateScheduler::OnDownloadProgress,
                                    weak_factory_.GetWeakPtr()),
                base::BindOnce(&UpdateScheduler::OnAppApplied,
                               weak_factory_.GetWeakPtr()),
                std::move(expected_version));
}

void UpdateScheduler::OnDownloadProgress(uint64_t received, uint64_t total) {
  const int percent =
      total == 0 ? -1
                 : static_cast<int>(100.0 * std::min(received, total) / total);
  if (state_.download_percent != percent) {
    state_.download_percent = percent;
    Publish();
  }
}

void UpdateScheduler::OnAppApplied(AppUpdateApplyResult result) {
  if (result.restarting || AppUpdateService::Get().RestartPending()) {
    state_.app = AppUpdateStatus::kRestart;
  } else if (result.manual_download.is_valid()) {
    manual_download_ = std::move(result.manual_download);
    state_.app = AppUpdateStatus::kManualDownload;
  } else {
    state_.app = AppUpdateStatus::kFailed;
  }
  Publish();
}

void UpdateScheduler::ApplyContainer(ContainerUpdateSource source) {
  if (!container_offer_ || !container_apply_ || Busy()) {
    return;
  }
  auto offer = std::move(*container_offer_);
  container_offer_.reset();
  state_.backend = BackendUpdateStatus::kApplying;
  Publish();
  container_apply_.Run(std::move(offer), source,
                       base::BindOnce(&UpdateScheduler::OnContainerApplied,
                                      weak_factory_.GetWeakPtr()));
}

void UpdateScheduler::OnContainerApplied(bool ok) {
  state_.backend =
      ok ? BackendUpdateStatus::kUpdated : BackendUpdateStatus::kFailed;
  Publish();
}

void UpdateScheduler::Publish() {
  ++state_.revision;
  observers_.Notify();
}

}  // namespace magican::runtime
