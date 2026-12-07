// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_UPDATE_SCHEDULER_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_UPDATE_SCHEDULER_H_

#include <stdint.h>

#include <optional>
#include <string>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/image_update.h"
#include "url/gurl.h"

namespace base {
template <typename T>
class NoDestructor;
}

namespace network {
class SharedURLLoaderFactory;
}

namespace magican::runtime {

struct AppUpdateApplyResult;

enum class AppUpdateStatus {
  kIdle,
  kChecking,
  kAvailable,
  kDownloading,
  kRestart,
  kCurrent,
  kManualDownload,
  kFailed,
};

enum class BackendUpdateStatus {
  kUnchecked,
  kUnavailable,
  kCurrent,
  kAvailable,
  kApplying,
  kUpdated,
  kFailed,
};

struct UpdateTrayState {
  bool enabled = false;
  uint64_t revision = 0;
  AppUpdateStatus app = AppUpdateStatus::kIdle;
  BackendUpdateStatus backend = BackendUpdateStatus::kUnchecked;
  std::string version;
  int download_percent = -1;
};

// One UI-sequence owner for scheduled checks and the native tray. A check is
// read-only. The timer can call the backend provider but never the app
// installer.
class UpdateScheduler {
 public:
  using Factory = scoped_refptr<network::SharedURLLoaderFactory>;
  using ContainerApply =
      base::RepeatingCallback<void(ContainerUpdateOffer,
                                   ContainerUpdateSource,
                                   base::OnceCallback<void(bool)>)>;

  static UpdateScheduler& Get();

  void Start(Factory factory, ContainerApply container_apply);
  void Stop();
  const UpdateTrayState& state() const;
  base::CallbackListSubscription Observe(base::RepeatingClosure observer);

  // Every click refers to a rendered revision. Only a manual download click
  // returns a URL, for normal navigation by the shell.
  GURL ClickApp(uint64_t revision);
  void ClickBackend(uint64_t revision);

 private:
  friend class base::NoDestructor<UpdateScheduler>;
  UpdateScheduler();
  ~UpdateScheduler();

  void OnTimer();
  void Check(bool auto_update_container);
  void OnChecked(bool auto_update_container, base::Value result);
  void ApplyApp();
  void OnDownloadProgress(uint64_t received, uint64_t total);
  void OnAppApplied(AppUpdateApplyResult result);
  void ApplyContainer(ContainerUpdateSource source);
  void OnContainerApplied(bool ok);
  bool Busy() const;
  void Publish();

  SEQUENCE_CHECKER(sequence_checker_);
  UpdateTrayState state_;
  GURL manual_download_;
  std::optional<ContainerUpdateOffer> container_offer_;
  Factory factory_;
  ContainerApply container_apply_;
  base::OneShotTimer timer_;
  base::RepeatingClosureList observers_;
  base::WeakPtrFactory<UpdateScheduler> weak_factory_{this};
};

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_UPDATE_SCHEDULER_H_
