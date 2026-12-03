// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_nudge.h"

#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/supports_user_data.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/sync/magican_sync_hub.h"
#include "chrome/browser/magican/sync/magican_sync_service.h"
#include "chrome/browser/profiles/profile.h"
#include "components/sync/service/sync_service.h"
#include "components/sync/service/sync_service_observer.h"
#include "content/public/browser/browser_thread.h"

namespace magican::sync {
namespace {

// The hub holds a wait for about 50s, then answers with the current version.
// Stay above that so the answer wins over this client's timeout.
constexpr base::TimeDelta kWaitTimeout = base::Seconds(70);
constexpr base::TimeDelta kInitialBackoff = base::Seconds(1);
constexpr base::TimeDelta kMaxBackoff = base::Minutes(5);
// The wait path allows at most 18 digits. Larger values are not polled.
constexpr int64_t kMaxVersion = 999999999999999999LL;

// SupportsUserData keys are compared by address.
constexpr char kNudgeKey[] = "magican.sync.nudge";

std::optional<int64_t> VersionFromJson(const base::DictValue& json) {
  if (std::optional<int> as_int = json.FindInt("version")) {
    if (*as_int < 0) {
      return std::nullopt;
    }
    return *as_int;
  }
  const std::optional<double> as_double = json.FindDouble("version");
  if (!as_double || !std::isfinite(*as_double) || *as_double < 0 ||
      *as_double > static_cast<double>(kMaxVersion)) {
    return std::nullopt;
  }
  const double whole = std::trunc(*as_double);
  if (whole != *as_double) {
    return std::nullopt;
  }
  const int64_t value = static_cast<int64_t>(whole);
  // A double past 2^53 can round up into a 19-digit value the wait path
  // rejects. Leave `since` unchanged rather than poll a path that cannot go.
  if (value < 0 || base::NumberToString(value).size() > 18) {
    return std::nullopt;
  }
  return value;
}

std::string WaitPath(std::string_view id, int64_t since) {
  return base::StrCat({"/api/magician/v2/browser-sync/", id, "/wait?since=",
                       base::NumberToString(since)});
}

class Nudge : public syncer::SyncServiceObserver,
              public base::SupportsUserData::Data {
 public:
  Nudge(scoped_refptr<MagicanSyncRoutes> routes, syncer::SyncService* service)
      : routes_(std::move(routes)), service_(service) {
    DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
    DCHECK(routes_);
    DCHECK(service_);
    observation_.Observe(service_);
    // After the constructor, so a rejected wait cannot re-enter it.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&Nudge::Arm, weak_factory_.GetWeakPtr()));
  }
  Nudge(const Nudge&) = delete;
  Nudge& operator=(const Nudge&) = delete;
  ~Nudge() override { request_.reset(); }

  void OnSyncShutdown(syncer::SyncService* sync) override {
    DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
    observation_.Reset();
    service_ = nullptr;
    request_.reset();
    weak_factory_.InvalidateWeakPtrs();
  }

 private:
  void Arm() {
    DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
    if (!service_ || request_) {
      return;
    }
    const std::string path =
        WaitPath(routes_->settings().sync_profile_id, since_);
    // StartHubRequest runs `done` before returning when the path is refused.
    // A loader can also finish inline. Either way the handle must not stay
    // set, or the next Arm would see it and never wait again.
    arming_ = true;
    finished_in_arm_ = false;
    std::unique_ptr<HubRequest> started = StartHubRequest(
        routes_, "GET", path, std::string(), kWaitTimeout,
        base::BindOnce(&Nudge::OnWait, weak_factory_.GetWeakPtr()),
        /*update_route_status=*/false);
    arming_ = false;
    if (started && !finished_in_arm_) {
      request_ = std::move(started);
    }
    finished_in_arm_ = false;
  }

  void OnWait(HubResponse response) {
    DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
    const bool nested = arming_;
    request_.reset();
    if (nested) {
      finished_in_arm_ = true;
    }
    if (!service_) {
      return;
    }
    const std::optional<int64_t> version =
        (!response.rejected && response.http_status == 200 && response.json)
            ? VersionFromJson(*response.json)
            : std::nullopt;
    if (!version) {
      const base::TimeDelta delay = backoff_;
      if (backoff_ < kMaxBackoff) {
        backoff_ = backoff_ * 2;
        if (backoff_ > kMaxBackoff) {
          backoff_ = kMaxBackoff;
        }
      }
      Schedule(delay);
      return;
    }
    backoff_ = kInitialBackoff;
    // Store first. TriggerRefresh no-ops until the engine is up, and a later
    // wait must not see the same version as new and spin.
    if (*version > since_) {
      since_ = *version;
      service_->TriggerRefresh(
          syncer::SyncService::TriggerRefreshSource::kLocalSync,
          service_->GetPreferredDataTypes());
    }
    if (!service_) {
      return;
    }
    Schedule(base::TimeDelta());
  }

  void Schedule(base::TimeDelta delay) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&Nudge::Arm, weak_factory_.GetWeakPtr()),
        delay);
  }

  const scoped_refptr<MagicanSyncRoutes> routes_;
  raw_ptr<syncer::SyncService> service_;
  base::ScopedObservation<syncer::SyncService, syncer::SyncServiceObserver>
      observation_{this};
  int64_t since_ = 0;
  base::TimeDelta backoff_ = kInitialBackoff;
  bool arming_ = false;
  bool finished_in_arm_ = false;
  std::unique_ptr<HubRequest> request_;
  base::WeakPtrFactory<Nudge> weak_factory_{this};
};

}  // namespace

void StartNudge(Profile& profile, syncer::SyncService* service) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (!service || profile.GetUserData(kNudgeKey)) {
    return;
  }
  scoped_refptr<MagicanSyncRoutes> routes = RoutesFor(profile);
  if (!routes) {
    return;
  }
  profile.SetUserData(kNudgeKey, std::make_unique<Nudge>(std::move(routes),
                                                         service));
}

}  // namespace magican::sync
