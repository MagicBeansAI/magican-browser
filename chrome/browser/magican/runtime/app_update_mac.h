// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_APP_UPDATE_MAC_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_APP_UPDATE_MAC_H_

#include <optional>
#include <string>

#include "base/files/scoped_file.h"
#include "chrome/browser/magican/runtime/app_update.h"

namespace magican::runtime {

struct AppUpdateInstall {
  AppUpdateInstall(AppUpdateRecord record,
                   base::FilePath receipt,
                   base::ScopedFD lease);
  AppUpdateInstall(AppUpdateInstall&&);
  AppUpdateInstall& operator=(AppUpdateInstall&&);
  ~AppUpdateInstall();

  AppUpdateRecord record;
  base::FilePath receipt;
  base::ScopedFD lease;
  // Empty when a previously staged copy has been verified and can be reused.
  base::FilePath download;
};

struct AppUpdatePreparation {
  AppUpdatePreparation();
  AppUpdatePreparation(AppUpdatePreparation&&);
  AppUpdatePreparation& operator=(AppUpdatePreparation&&);
  ~AppUpdatePreparation();

  std::optional<AppUpdateInstall> install;
  std::string error;
  bool offer_manual_download = false;
};

// This worker seam never calls NSBundle's current-bundle APIs. The service
// captures the running bundle path on the browser sequence.
bool VerifyRunningAppUpdateBundle(const base::FilePath& bundle);
AppUpdatePreparation PrepareAppUpdate(const base::FilePath& bundle,
                                      bool from_disk_image,
                                      const AppUpdateAsset& asset);
base::expected<AppUpdateInstall, std::string> StageDownloadedAppUpdate(
    AppUpdateInstall install,
    const AppUpdateAsset& asset);

// Runs only in the staging browser's clean shutdown, after the relauncher
// has started watching it. Startup finalizes an exchange even if shutdown
// ended before the backup was renamed or the receipt was advanced.
void SwapAppUpdateAtExit(AppUpdateInstall install);
void FinalizeAppUpdate(const base::FilePath& bundle,
                       const base::Version& running_version);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_APP_UPDATE_MAC_H_
