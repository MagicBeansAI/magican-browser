// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_APP_UPDATE_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_APP_UPDATE_SERVICE_H_

#include <stdint.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/sequence_checker.h"
#include "chrome/browser/magican/runtime/app_update_mac.h"

namespace base {
template <typename T>
class NoDestructor;
}

namespace net {
struct RedirectInfo;
}

namespace network {
class SharedURLLoaderFactory;
class SimpleURLLoader;
namespace mojom {
class URLResponseHead;
}
}  // namespace network

namespace magican::runtime {

struct AppUpdateApplyResult {
  AppUpdateApplyResult();
  AppUpdateApplyResult(AppUpdateApplyResult&&);
  AppUpdateApplyResult& operator=(AppUpdateApplyResult&&);
  ~AppUpdateApplyResult();

  bool restarting = false;
  std::string error;
  // The user can choose this verified URL for an ordinary browser download
  // when the installed bundle's location refuses an in-place update.
  GURL manual_download;
};

// UI-sequence owner. Check is read-only. Only a native click admission may
// call Apply. App updates do not use the backend lifecycle owner marker.
class AppUpdateService {
 public:
  using Factory = scoped_refptr<network::SharedURLLoaderFactory>;
  using CheckCallback = base::OnceCallback<void(AppUpdateCheckState)>;
  using Progress =
      base::RepeatingCallback<void(uint64_t received, uint64_t total)>;
  using ApplyCallback = base::OnceCallback<void(AppUpdateApplyResult)>;

  static AppUpdateService& Get();
  static bool FeedConfigured();

  AppUpdateService(const AppUpdateService&) = delete;
  AppUpdateService& operator=(const AppUpdateService&) = delete;

  void MaybeFinalizeOnStartup();
  void Check(Factory factory, CheckCallback callback);
  // `expected_version` is the tray's optional pin. `expected_offer`, when
  // set, is the release the page showed: version and artifact must both
  // match the fresh signed feed, or Apply refuses before any download. An
  // empty pin still restarts a staged app; a page offer restarts one only
  // when it is that staged release.
  void Apply(Factory factory,
             Progress progress,
             ApplyCallback callback,
             std::string expected_version = {},
             std::optional<AppUpdateOfferMatch> expected_offer = std::nullopt);
  bool RestartPending() const;
  std::optional<AppUpdateAsset> StagedOffer() const;

 private:
  friend class base::NoDestructor<AppUpdateService>;
  AppUpdateService();
  ~AppUpdateService();

  void OnRunningSignature(Factory factory, bool signed_running);
  void FetchFeed(Factory factory);
  void OnFeed(std::optional<std::string> body);
  void OnRedirect(bool download,
                  const GURL& previous,
                  const net::RedirectInfo& redirect,
                  const network::mojom::URLResponseHead& response,
                  std::vector<std::string>* remove_headers);
  void FinishCheck(AppUpdateCheckState state);
  void OnApplyCheck(Factory factory,
                    Progress progress,
                    std::string expected_version,
                    std::optional<AppUpdateOfferMatch> expected_offer,
                    AppUpdateCheckState state);
  void OnPrepared(Factory factory,
                  Progress progress,
                  AppUpdateAsset asset,
                  AppUpdatePreparation preparation);
  void OnDownloaded(base::FilePath file);
  void OnStage(base::expected<AppUpdateInstall, std::string> result);
  void FinishApply(AppUpdateApplyResult result);

  SEQUENCE_CHECKER(sequence_checker_);
  std::vector<CheckCallback> checks_;
  std::optional<bool> signed_running_;
  std::optional<AppUpdateAsset> offer_;
  std::unique_ptr<network::SimpleURLLoader> feed_loader_;
  std::unique_ptr<network::SimpleURLLoader> dmg_loader_;
  ApplyCallback apply_;
  std::optional<AppUpdateInstall> download_install_;
  std::optional<AppUpdateAsset> download_asset_;
  // The release being prepared, then the one waiting for a restart.
  std::optional<AppUpdateAsset> pending_stage_;
  std::optional<AppUpdateAsset> staged_;
  bool armed_ = false;
};

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_APP_UPDATE_SERVICE_H_
