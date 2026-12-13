// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_history_batcher.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/raw_ref.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/supports_user_data.h"
#include "base/task/bind_post_task.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/magican/sync/magican_sync_hub.h"
#include "chrome/browser/magican/sync/magican_sync_routes.h"
#include "chrome/browser/magican/sync/magican_sync_service.h"
#include "chrome/browser/profiles/profile.h"
#include "components/history/core/browser/history_service.h"
#include "components/history/core/browser/history_service_observer.h"
#include "components/prefs/pref_service.h"
#include "components/sync/base/pref_names.h"
#include "components/sync/service/sync_service.h"
#include "components/sync/service/sync_service_observer.h"
#include "net/base/url_util.h"
#include "url/gurl.h"

namespace magican::sync {
namespace {

constexpr char kHistoryBatcherKey[] = "magican.sync.history_batcher";
constexpr auto kBatchDelay = base::Seconds(10);
constexpr auto kRequestTimeout = base::Seconds(4);
constexpr auto kMaxRetention = base::Seconds(30);
constexpr size_t kMaxPending = 40;
constexpr size_t kMaxBatch = 10;

GURL RedactHistoryUrl(const GURL& url) {
  if (!url.SchemeIsHTTPOrHTTPS() || url.spec().size() > 4096) {
    return GURL();
  }
  GURL::Replacements remove;
  remove.ClearUsername();
  remove.ClearPassword();
  remove.ClearRef();
  remove.ClearQuery();
  GURL safe = url.ReplaceComponents(remove);
  constexpr std::string_view kSecret[] = {
      "token", "secret", "password", "passwd", "auth", "key", "session",
      "csrf",  "xsrf",   "cookie",   "otp",    "cvv",  "card"};
  for (net::QueryIterator query(url); !query.IsAtEnd(); query.Advance()) {
    const auto key = base::UnescapeBinaryURLComponent(
        query.GetKey(), base::UnescapeRule::REPLACE_PLUS_WITH_SPACE);
    const auto lower = base::ToLowerASCII(key);
    const bool secret =
        std::ranges::any_of(kSecret, [&](std::string_view hint) {
          return lower.find(hint) != std::string::npos;
        });
    safe = net::AppendQueryParameter(
        safe, key, secret ? "[REDACTED]" : query.GetUnescapedValue());
  }
  return safe.spec().size() <= 4096 ? safe : GURL();
}

struct Visit {
  history::EncryptedHistoryVersion source;
  std::string url;
  std::string title;
  base::Time time;
  base::TimeTicks queued_at;
};

class HistoryBatcher : public base::SupportsUserData::Data,
                       public history::HistoryServiceObserver,
                       public syncer::SyncServiceObserver {
 public:
  HistoryBatcher(Profile& profile,
                 scoped_refptr<MagicanSyncRoutes> routes,
                 syncer::SyncService& sync,
                 history::HistoryService& history)
      : profile_(profile),
        routes_(std::move(routes)),
        sync_(&sync),
        prefix_(base::StrCat({"/api/magician/v2/browser-sync/",
                              routes_->settings().sync_profile_id})) {
    history_observation_.Observe(&history);
    sync_observation_.Observe(sync_);
  }

  void OnURLVisited(history::HistoryService*,
                    const history::VisitedURLInfo& info) override {
    if (!Eligible() || !info.encrypted_sync_version || info.url_row.hidden()) {
      return;
    }
    const auto& source = *info.encrypted_sync_version;
    if (source.entity_id.empty() || source.entity_id.size() > 256 ||
        source.version <= 0 || info.visit_row.visit_time.is_null() ||
        pending_.size() == kMaxPending) {
      return;
    }
    const GURL safe = RedactHistoryUrl(info.url_row.url());
    if (!safe.is_valid()) {
      return;
    }
    std::string title;
    base::TruncateUTF8ToByteSize(base::UTF16ToUTF8(info.url_row.title()), 512,
                                 &title);
    pending_.push_back({source, safe.spec(), std::move(title),
                        info.visit_row.visit_time, base::TimeTicks::Now()});
    Arm();
  }

  void HistoryServiceBeingDeleted(history::HistoryService*) override {
    history_observation_.Reset();
    Stop();
  }

  void OnStateChanged(syncer::SyncService*) override {
    if (!Eligible()) {
      Stop();
    }
  }

  void OnSyncShutdown(syncer::SyncService*) override {
    sync_observation_.Reset();
    sync_ = nullptr;
    Stop();
  }

 private:
  bool Eligible() const {
    const auto settings = ReadSyncSettings(*profile_->GetPrefs());
    return history_observation_.IsObserving() && sync_ && settings &&
           settings->sync_profile_id == routes_->settings().sync_profile_id &&
           settings->route == routes_->settings().route &&
           profile_->GetPrefs()->GetBoolean(
               syncer::prefs::kMagicanSyncHistory) &&
           sync_->GetActiveDataTypes().Has(syncer::HISTORY);
  }

  bool ExchangeCurrent() const {
    return Eligible() && revision_ == routes_->route_revision();
  }

  void Stop() {
    weak_factory_.InvalidateWeakPtrs();
    pending_.clear();
    timer_.Stop();
    FinishBatch();
  }

  void Arm() {
    if (Eligible() && !pending_.empty() && !batch_active_ &&
        !timer_.IsRunning()) {
      timer_.Start(FROM_HERE, kBatchDelay,
                   base::BindOnce(&HistoryBatcher::BeginBatch,
                                  weak_factory_.GetWeakPtr()));
    }
  }

  void BeginBatch() {
    if (!Eligible()) {
      Stop();
      return;
    }
    routes_->Refresh();
    revision_ = routes_->route_revision();
    batch_active_ = true;
    const auto after = base::TimeTicks::Now() - kMaxRetention;
    while (!pending_.empty() && batch_.size() < kMaxBatch) {
      if (pending_.front().queued_at >= after) {
        batch_.push_back(std::move(pending_.front()));
      }
      pending_.pop_front();
    }
    if (batch_.empty()) {
      FinishBatch();
      return;
    }
    Send(
        "GET", "/history-memory", {},
        base::BindOnce(&HistoryBatcher::OnConsent, weak_factory_.GetWeakPtr()));
  }

  void OnConsent(HubResponse response) {
    request_.reset();
    const auto* consent =
        response.json ? response.json->FindDict("consent") : nullptr;
    const auto* revision = consent ? consent->FindString("revision") : nullptr;
    if (!ExchangeCurrent() || !revision ||
        !base::Uuid::ParseLowercase(*revision).is_valid() ||
        !response.json->FindBool("accepts_history_visits").value_or(false)) {
      Stop();
      return;
    }
    consent_ = *revision;
    VerifyNext();
  }

  void VerifyNext() {
    if (!ExchangeCurrent()) {
      Stop();
      return;
    }
    while (!batch_.empty() &&
           base::TimeTicks::Now() - batch_.front().queued_at > kMaxRetention) {
      batch_.pop_front();
    }
    if (batch_.empty()) {
      if (verified_.empty()) {
        FinishBatch();
        return;
      }
      Send("POST", "/history-memory",
           base::DictValue()
               .Set("consent_revision", consent_)
               .Set("visits", std::move(verified_)),
           base::BindOnce(&HistoryBatcher::OnSubmitted,
                          weak_factory_.GetWeakPtr()));
      return;
    }
    const auto& visit = batch_.front();
    Send("POST", "/history-source",
         base::DictValue()
             .Set("entity_id", visit.source.entity_id)
             .Set("version", base::NumberToString(visit.source.version))
             .Set("consent_revision", consent_),
         base::BindOnce(&HistoryBatcher::OnProof, weak_factory_.GetWeakPtr()));
  }

  void OnProof(HubResponse response) {
    request_.reset();
    if (!ExchangeCurrent() || response.rejected ||
        (response.http_status != 200 && response.http_status != 204)) {
      Stop();
      return;
    }
    const auto& visit = batch_.front();
    if (response.json && response.json->FindBool("incoming").value_or(false) &&
        base::TimeTicks::Now() - visit.queued_at <= kMaxRetention) {
      verified_.Append(
          base::DictValue()
              .Set("entity_id", visit.source.entity_id)
              .Set("version", base::NumberToString(visit.source.version))
              .Set("url", visit.url)
              .Set("title", visit.title)
              .Set("visited_at_ms",
                   static_cast<double>(
                       visit.time.InMillisecondsSinceUnixEpoch())));
    }
    batch_.pop_front();
    VerifyNext();
  }

  void OnSubmitted(HubResponse) { FinishBatch(); }

  void FinishBatch() {
    request_.reset();
    batch_active_ = false;
    batch_.clear();
    verified_.clear();
    consent_.clear();
    Arm();
  }

  void Send(std::string_view method,
            std::string_view suffix,
            base::DictValue body,
            base::OnceCallback<void(HubResponse)> done) {
    const auto serialized =
        body.empty() ? std::optional<std::string>("") : base::WriteJson(body);
    if (!serialized) {
      Stop();
      return;
    }
    request_ = StartHubRequest(
        routes_, method, base::StrCat({prefix_, suffix}), *serialized,
        kRequestTimeout, base::BindPostTaskToCurrentDefault(std::move(done)),
        /*update_route_status=*/false, revision_);
  }

  const raw_ref<Profile> profile_;
  const scoped_refptr<MagicanSyncRoutes> routes_;
  raw_ptr<syncer::SyncService> sync_;
  const std::string prefix_;
  bool batch_active_ = false;
  uint64_t revision_ = 0;
  std::string consent_;
  std::deque<Visit> pending_;
  std::deque<Visit> batch_;
  base::ListValue verified_;
  base::OneShotTimer timer_;
  std::unique_ptr<HubRequest> request_;
  base::ScopedObservation<history::HistoryService,
                          history::HistoryServiceObserver>
      history_observation_{this};
  base::ScopedObservation<syncer::SyncService, syncer::SyncServiceObserver>
      sync_observation_{this};
  base::WeakPtrFactory<HistoryBatcher> weak_factory_{this};
};

}  // namespace

void StartHistoryBatcher(Profile& profile,
                         syncer::SyncService* sync,
                         history::HistoryService* history_service) {
  if (!sync || !history_service || profile.IsOffTheRecord() ||
      !profile.IsRegularProfile() || profile.GetUserData(kHistoryBatcherKey)) {
    return;
  }
  if (auto routes = RoutesFor(profile)) {
    profile.SetUserData(kHistoryBatcherKey, std::make_unique<HistoryBatcher>(
                                                profile, std::move(routes),
                                                *sync, *history_service));
  }
}

}  // namespace magican::sync
