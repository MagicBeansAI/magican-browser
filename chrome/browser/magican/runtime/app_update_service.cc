// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/app_update_service.h"

#include <algorithm>
#include <utility>

#include "base/apple/bundle_locations.h"
#include "base/command_line.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "chrome/browser/lifetime/application_lifetime.h"
#include "chrome/browser/lifetime/browser_shutdown.h"
#include "chrome/browser/mac/install_from_dmg.h"
#include "chrome/browser/magican/automation/default_socket_policy.h"
#include "chrome/browser/magican/common/headless_gate.h"
#include "chrome/browser/magican/runtime/app_update_key.h"
#include "chrome/common/magican_features.h"
#include "components/version_info/version_info.h"
#include "net/base/load_flags.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "net/url_request/redirect_info.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "url/origin.h"

namespace magican::runtime {
namespace {

constexpr char kFeedError[] = "Could not check the browser update feed.";
constexpr char kDownloadError[] = "Could not download the browser update.";
constexpr char kNoUpdate[] = "No app update available";
constexpr char kOfferChanged[] = "The offered app update changed. Check again.";
constexpr base::TaskTraits kAppUpdateTasks = {base::MayBlock(),
                                              base::WithBaseSyncPrimitives(),
                                              base::TaskPriority::USER_VISIBLE};

constexpr net::NetworkTrafficAnnotationTag kAppUpdateTraffic =
    net::DefineNetworkTrafficAnnotation("magican_browser_update", R"(
      semantics {
        sender: "Magican browser update"
        description:
          "Checks a signed browser update feed and downloads the verified "
          "release disk image for an in-place install requested by the user."
        trigger:
          "A user asks to check for updates or install a release, or the "
          "browser's configured update schedule requests a check."
        data: "No user data. GET requests without cookies or credentials."
        destination: WEBSITE
        internal {
          contacts { owners: "//chrome/browser/magican/runtime/BUILD.gn" }
        }
        user_data { type: NONE }
        last_reviewed: "2026-12-07"
      }
      policy {
        cookies_allowed: NO
        setting:
          "The user can disable scheduled checks in Settings or turn off "
          "MagicanSelfUpdate."
        policy_exception_justification: "Magican-specific browser updates."
      })");

bool InteractiveAppUpdate() {
  const auto& command_line = *base::CommandLine::ForCurrentProcess();
  return !SkipDesktopSingletonWhenHeadless("app update") &&
         !command_line.HasSwitch(automation::kControlFdSwitch) &&
         automation::GetDefaultSocketSkip(
             command_line, /*using_default_user_data_dir=*/true) ==
             automation::DefaultSocketSkip::kNone;
}

std::unique_ptr<network::SimpleURLLoader> CreateRequest(const GURL& url,
                                                        base::TimeDelta ttl) {
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = url;
  request->method = "GET";
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->load_flags = net::LOAD_DISABLE_CACHE;
  auto loader =
      network::SimpleURLLoader::Create(std::move(request), kAppUpdateTraffic);
  loader->SetTimeoutDuration(ttl);
  return loader;
}

AppUpdateApplyResult ApplyError(std::string error) {
  AppUpdateApplyResult result;
  result.error = std::move(error);
  return result;
}

}  // namespace

AppUpdateApplyResult::AppUpdateApplyResult() = default;
AppUpdateApplyResult::AppUpdateApplyResult(AppUpdateApplyResult&&) = default;
AppUpdateApplyResult& AppUpdateApplyResult::operator=(AppUpdateApplyResult&&) =
    default;
AppUpdateApplyResult::~AppUpdateApplyResult() = default;

AppUpdateService& AppUpdateService::Get() {
  static base::NoDestructor<AppUpdateService> service;
  return *service;
}

bool AppUpdateService::FeedConfigured() {
  return base::FeatureList::IsEnabled(chrome::features::kMagicanSelfUpdate) &&
         IsAppUpdateHttpsUrl(GURL(kAppUpdateFeedUrl)) &&
         IsAppUpdateHttpsUrl(GURL(kAppUpdateDmgBaseUrl)) &&
         AppUpdateKeyConfigured(kAppUpdatePublicKey);
}

AppUpdateService::AppUpdateService() = default;
AppUpdateService::~AppUpdateService() = default;

void AppUpdateService::MaybeFinalizeOnStartup() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!FeedConfigured() || !InteractiveAppUpdate()) {
    return;
  }
  base::ThreadPool::PostTask(
      FROM_HERE, kAppUpdateTasks,
      base::BindOnce(&FinalizeAppUpdate, base::apple::OuterBundlePath(),
                     version_info::GetVersion()));
}

void AppUpdateService::Check(Factory factory, CheckCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!FeedConfigured() || !InteractiveAppUpdate()) {
    AppUpdateCheckState state;
    state.feed_configured = FeedConfigured();
    std::move(callback).Run(std::move(state));
    return;
  }
  checks_.push_back(std::move(callback));
  if (checks_.size() > 1) {
    return;
  }
  if (signed_running_) {
    OnRunningSignature(std::move(factory), *signed_running_);
    return;
  }
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, kAppUpdateTasks,
          base::BindOnce(&VerifyRunningAppUpdateBundle,
                         base::apple::OuterBundlePath()),
          base::BindOnce(&AppUpdateService::OnRunningSignature,
                         base::Unretained(this), std::move(factory)))) {
    FinishCheck({.error = kFeedError});
  }
}

void AppUpdateService::OnRunningSignature(Factory factory,
                                          bool signed_running) {
  signed_running_ = signed_running;
  if (!signed_running) {
    FinishCheck({});
    return;
  }
  FetchFeed(std::move(factory));
}

void AppUpdateService::FetchFeed(Factory factory) {
  if (!factory) {
    FinishCheck({.error = kFeedError});
    return;
  }
  feed_loader_ = CreateRequest(GURL(kAppUpdateFeedUrl), base::Seconds(30));
  feed_loader_->SetOnRedirectCallback(base::BindRepeating(
      &AppUpdateService::OnRedirect, base::Unretained(this), false));
  feed_loader_->DownloadToString(
      factory.get(),
      base::BindOnce(&AppUpdateService::OnFeed, base::Unretained(this)),
      kMaxAppUpdateFeedBytes);
}

void AppUpdateService::OnFeed(std::optional<std::string> body) {
  feed_loader_.reset();
  if (!body) {
    FinishCheck({.error = kFeedError});
    return;
  }
  auto update =
      ReadAppUpdateFeed(*body, kAppUpdatePublicKey, GURL(kAppUpdateDmgBaseUrl),
                        version_info::GetVersion());
  if (!update.has_value()) {
    FinishCheck({.error = std::move(update.error())});
    return;
  }
  offer_ = std::move(*update);
  AppUpdateCheckState state;
  state.feed_checked = true;
  if (offer_) {
    state.version = offer_->version.GetString();
    state.url = offer_->url.spec();
    state.size = base::NumberToString(offer_->size);
    state.sha256 = base::ToLowerASCII(base::HexEncode(offer_->sha256));
  }
  FinishCheck(std::move(state));
}

void AppUpdateService::OnRedirect(
    bool download,
    const GURL& previous,
    const net::RedirectInfo& redirect,
    const network::mojom::URLResponseHead& response,
    std::vector<std::string>* remove_headers) {
  if (download) {
    if (!IsAppUpdateAssetUrl(redirect.new_url, GURL(kAppUpdateDmgBaseUrl))) {
      OnDownloaded({});
    }
    return;
  }
  if (!IsAppUpdateHttpsUrl(redirect.new_url) ||
      !url::Origin::Create(GURL(kAppUpdateFeedUrl))
           .IsSameOriginWith(redirect.new_url)) {
    OnFeed(std::nullopt);
  }
}

void AppUpdateService::FinishCheck(AppUpdateCheckState state) {
  // FinishCheck runs only after the feed gate. An unconfigured check
  // returns before this, with feed_configured left false.
  state.feed_configured = true;
  if (state.version.empty()) {
    offer_.reset();
  }
  auto checks = std::exchange(checks_, {});
  for (auto& callback : checks) {
    std::move(callback).Run(state);
  }
}

void AppUpdateService::Apply(
    Factory factory,
    Progress progress,
    ApplyCallback callback,
    std::string expected_version,
    std::optional<AppUpdateOfferMatch> expected_offer) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!FeedConfigured() || !InteractiveAppUpdate()) {
    std::move(callback).Run(ApplyError(kNoUpdate));
    return;
  }
  if (apply_) {
    std::move(callback).Run(
        ApplyError("An app update is already in progress."));
    return;
  }
  apply_ = std::move(callback);
  if (armed_) {
    // A page click names the staged release and restarts it. Any other
    // release is refused. The tray's empty pin still restarts; its version
    // pin, used only while a download is offered, does not restart a
    // different staged app.
    if (expected_offer) {
      if (!staged_ || !SameAppUpdateOffer(*staged_, *expected_offer)) {
        FinishApply(ApplyError(kOfferChanged));
        return;
      }
    } else if (!expected_version.empty()) {
      FinishApply(ApplyError("An app update is already staged."));
      return;
    }
    AppUpdateApplyResult result;
    result.restarting = true;
    FinishApply(std::move(result));
    chrome::AttemptRestart();
    return;
  }
  auto apply_factory = factory;
  Check(std::move(factory),
        base::BindOnce(&AppUpdateService::OnApplyCheck, base::Unretained(this),
                       std::move(apply_factory), std::move(progress),
                       std::move(expected_version), std::move(expected_offer)));
}

void AppUpdateService::OnApplyCheck(
    Factory factory,
    Progress progress,
    std::string expected_version,
    std::optional<AppUpdateOfferMatch> expected_offer,
    AppUpdateCheckState state) {
  if (!offer_ || offer_->version.GetString() != state.version) {
    FinishApply(ApplyError(state.error.empty() ? kNoUpdate : state.error));
    return;
  }
  if (expected_offer) {
    if (!SameAppUpdateOffer(*offer_, *expected_offer)) {
      FinishApply(ApplyError(kOfferChanged));
      return;
    }
  } else if (!expected_version.empty() && state.version != expected_version) {
    FinishApply(ApplyError(kOfferChanged));
    return;
  }
  auto asset = *offer_;
  auto preparation_asset = asset;
  const bool from_image = IsAppRunningFromReadOnlyDiskImage().status ==
                          DiskImageStatus::kRunningFromDiskImage;
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, kAppUpdateTasks,
          base::BindOnce(&PrepareAppUpdate, base::apple::OuterBundlePath(),
                         from_image, std::move(preparation_asset)),
          base::BindOnce(&AppUpdateService::OnPrepared, base::Unretained(this),
                         std::move(factory), std::move(progress),
                         std::move(asset)))) {
    FinishApply(ApplyError("Could not prepare the app update."));
  }
}

void AppUpdateService::OnPrepared(Factory factory,
                                  Progress progress,
                                  AppUpdateAsset asset,
                                  AppUpdatePreparation preparation) {
  pending_stage_ = asset;
  if (!preparation.install) {
    pending_stage_.reset();
    auto result = ApplyError(std::move(preparation.error));
    if (preparation.offer_manual_download) {
      result.manual_download = asset.url;
    }
    FinishApply(std::move(result));
    return;
  }
  if (preparation.install->download.empty()) {
    OnStage(std::move(*preparation.install));
    return;
  }
  if (!factory) {
    pending_stage_.reset();
    FinishApply(ApplyError(kDownloadError));
    return;
  }
  const int64_t limit = asset.size;
  download_install_ = std::move(preparation.install);
  download_asset_ = std::move(asset);
  dmg_loader_ = CreateRequest(download_asset_->url, base::Minutes(20));
  dmg_loader_->SetOnRedirectCallback(base::BindRepeating(
      &AppUpdateService::OnRedirect, base::Unretained(this), true));
  if (progress) {
    dmg_loader_->SetOnDownloadProgressCallback(base::BindRepeating(
        [](const Progress& callback, uint64_t total, uint64_t received) {
          callback.Run(std::min(total, received), total);
        },
        std::move(progress), static_cast<uint64_t>(limit)));
  }
  dmg_loader_->DownloadToFile(
      factory.get(),
      base::BindOnce(&AppUpdateService::OnDownloaded, base::Unretained(this)),
      download_install_->download, limit);
}

void AppUpdateService::OnDownloaded(base::FilePath file) {
  const bool downloaded = !file.empty() && file == download_install_->download;
  dmg_loader_.reset();
  if (!downloaded) {
    download_install_.reset();
    download_asset_.reset();
    pending_stage_.reset();
    FinishApply(ApplyError(kDownloadError));
    return;
  }
  auto install = std::move(*download_install_);
  auto asset = std::move(*download_asset_);
  download_install_.reset();
  download_asset_.reset();
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, kAppUpdateTasks,
          base::BindOnce(&StageDownloadedAppUpdate, std::move(install),
                         std::move(asset)),
          base::BindOnce(&AppUpdateService::OnStage, base::Unretained(this)))) {
    pending_stage_.reset();
    FinishApply(ApplyError("Could not stage the app update."));
  }
}

void AppUpdateService::OnStage(
    base::expected<AppUpdateInstall, std::string> result) {
  if (!result.has_value()) {
    pending_stage_.reset();
    FinishApply(ApplyError(std::move(result.error())));
    return;
  }
  staged_ = std::move(pending_stage_);
  armed_ = true;
  browser_shutdown::SetMagicanUpdateAtExit(
      base::BindOnce(&SwapAppUpdateAtExit, std::move(*result)));
  AppUpdateApplyResult applied;
  applied.restarting = true;
  FinishApply(std::move(applied));
  chrome::AttemptRestart();
}

void AppUpdateService::FinishApply(AppUpdateApplyResult result) {
  std::move(apply_).Run(std::move(result));
}

bool AppUpdateService::RestartPending() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return armed_;
}

std::optional<AppUpdateAsset> AppUpdateService::StagedOffer() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return staged_;
}

}  // namespace magican::runtime
