// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/startup_packaged_exchange.h"

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/startup/startup_exchange.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/common/magican_ui_origin.h"
#include "crypto/hash.h"
#include "url/origin.h"

namespace magican::startup {
namespace {

constexpr char kSnapshotPath[] = "/api/magician/v2/startup/snapshot";
constexpr char kClaimPath[] = "/api/magician/v2/startup/document";
constexpr char kReadinessPath[] = "/api/magician/v2/startup";
constexpr base::TimeDelta kBudget = base::Seconds(45);
constexpr base::TimeDelta kWireBudget = base::Seconds(3);
constexpr std::array kRetryDelays{base::Seconds(1), base::Seconds(2),
                                  base::Seconds(4), base::Seconds(8),
                                  base::Seconds(16)};
using State = StartupSession::AcquisitionState;

class PackagedRouteObserver : public settings::EngineRouteObserver {
 public:
  PackagedRouteObserver() { settings::AddEngineRouteObserver(this); }
  ~PackagedRouteObserver() override {
    settings::RemoveEngineRouteObserver(this);
  }

  void Add(const CustodyOwner& owner, uintptr_t profile_key) {
    if (auto [it, added] = profiles_.try_emplace(
            owner.path, ProfileBinding{owner, profile_key,
                                       settings::EngineRouteRevision()});
        !added) {
      it->second.key = profile_key;
    }
    // A notification from the settings worker might still be queued.
    OnEngineRouteChanged(settings::EngineRouteRevision());
  }

  void OnEngineRouteChanged(uint64_t revision) override {
    for (auto& entry : profiles_) {
      auto& binding = entry.second;
      if (binding.revision >= revision) {
        continue;
      }
      binding.revision = revision;
      RetirePackagedCredential(binding.owner, binding.key, std::nullopt, true,
                               base::DoNothing());
    }
  }

 private:
  struct ProfileBinding {
    CustodyOwner owner;
    uintptr_t key;
    uint64_t revision;
  };
  std::map<base::FilePath, ProfileBinding> profiles_;
};

std::optional<edge::SelectedEngineRoute> PackagedRoute(uint64_t revision) {
  auto route = edge::ReadSelectedSettingsEngineRoute();
  if (!route || route->revision != revision ||
      !url::Origin::Create(route->url)
           .IsSameOriginWith(GURL(chrome::kMagicianEngineOrigin))) {
    return std::nullopt;
  }
  return route;
}

std::optional<credential::InboundHttp> Post(
    const CustodySession& session,
    credential::FetchTransport& transport,
    std::string_view path,
    std::string body,
    bool feed_first_header) {
  credential::OutboundHttp request;
  request.method = "POST";
  request.url =
      base::StrCat({url::Origin::Create(session.engine()).Serialize(), path});
  request.has_body = true;
  request.body = std::move(body);
  request.headers.emplace_back("authorization",
                               base::StrCat({"Bearer ", session.bearer()}));
  request.headers.emplace_back("content-type", "application/json");
  if (feed_first_header) {
    request.headers.emplace_back("x-magican-feed-first", "3");
  }
  auto reply = transport.Send(request);
  std::ranges::fill(request.headers.front().second, '\0');
  return reply ? std::optional(std::move(*reply)) : std::nullopt;
}

enum class ProbeResult { kReady, kWaiting, kIncompatible };

ProbeResult ProbeReadiness(const GURL& engine,
                           credential::FetchTransport& transport) {
  credential::OutboundHttp request;
  request.method = "GET";
  request.url = engine.Resolve(kReadinessPath).spec();
  auto reply = transport.Send(request);
  if (!reply || reply->status == 503) {
    return ProbeResult::kWaiting;
  }
  if (reply->status != 200) {
    return ProbeResult::kIncompatible;
  }
  const auto body =
      base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  const auto* protocol = body ? body->FindDict("protocol") : nullptr;
  const auto* capabilities = body ? body->FindDict("capabilities") : nullptr;
  const auto min = protocol ? protocol->FindInt("min") : std::nullopt;
  const auto max = protocol ? protocol->FindInt("max") : std::nullopt;
  const auto api = capabilities ? capabilities->FindBool("api") : std::nullopt;
  if (!min || !max || !api || *min > 1 || *max < 1) {
    return ProbeResult::kIncompatible;
  }
  return *api ? ProbeResult::kReady : ProbeResult::kWaiting;
}

enum class AttemptResult {
  kTransient,
  kSignIn,
  kSignInAgain,
  kTerminal,
  kGrant
};

struct AttemptReply {
  AttemptResult result = AttemptResult::kSignIn;
  std::optional<base::Uuid> record;
  std::optional<BearerTag> tag;
  std::string grant;
};

AttemptReply ExchangeOnce(CustodyOwner owner,
                          CustodyTicket ticket,
                          uint64_t route_revision,
                          std::optional<base::Uuid> record,
                          std::string body,
                          base::TimeTicks stop) {
  auto route = PackagedRoute(route_revision);
  if (!ticket.current() || !route) {
    return {};
  }
  auto session = ReadCustody(owner, route->url);
  if (!ticket.current()) {
    return {};
  }
  if (!session) {
    AttemptReply reply;
    if (session.error() == CustodyResult::kExpired) {
      reply.result = AttemptResult::kSignInAgain;
    }
    return reply;
  }
  if (record && session->record() != *record) {
    return {};
  }
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(kWireBudget);
  const ProbeResult probe = ProbeReadiness(route->url, *transport);
  AttemptReply reply;
  reply.record = session->record();
  if (probe != ProbeResult::kReady || base::TimeTicks::Now() >= stop) {
    reply.result = probe == ProbeResult::kIncompatible
                       ? AttemptResult::kTerminal
                       : AttemptResult::kTransient;
    return reply;
  }
  if (!ticket.current() || !PackagedRoute(route_revision) ||
      base::TimeTicks::Now() >= stop) {
    return reply;
  }
  if (session->expiry() <= base::Time::Now()) {
    reply.result = AttemptResult::kSignInAgain;
    return reply;
  }
  auto response =
      Post(*session, *transport, kSnapshotPath, std::move(body), true);
  if (!ticket.current() || !PackagedRoute(route_revision)) {
    return reply;
  }
  if (!response) {
    reply.result = AttemptResult::kTransient;
  } else if (response->status == 503) {
    auto json =
        base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
    const auto* code = json ? json->FindString("error") : nullptr;
    reply.result = code && *code == "projection_pending" &&
                           json->FindBool("retryable").value_or(false)
                       ? AttemptResult::kTransient
                       : AttemptResult::kTerminal;
  } else if (response->status == 200) {
    reply.result = AttemptResult::kGrant;
    reply.tag = crypto::hash::Sha256(session->bearer());
    reply.grant = std::move(response->body);
  } else if (response->status == 401 || response->status == 403) {
    reply.result = AttemptResult::kSignInAgain;
    reply.tag = crypto::hash::Sha256(session->bearer());
  } else {
    reply.result = AttemptResult::kTerminal;
  }
  return reply;
}

class PackagedAcquisition;
using Acquisitions =
    std::map<base::FilePath, std::unique_ptr<PackagedAcquisition>>;

Acquisitions& Active() {
  static base::NoDestructor<Acquisitions> active;
  return *active;
}

class PackagedAcquisition {
 public:
  PackagedAcquisition(CustodyOwner owner,
                      uintptr_t profile_key,
                      CustodyTicket ticket,
                      base::RepeatingCallback<bool()> document_current)
      : owner_(std::move(owner)),
        profile_key_(profile_key),
        document_current_(std::move(document_current)),
        ticket_(std::move(ticket)),
        route_revision_(settings::EngineRouteRevision()),
        attempt_(GetStartupSession().exchange_attempt_id(profile_key)),
        recovery_(GetStartupSession().RecoveryGeneration(profile_key)),
        stop_(base::TimeTicks::Now() + kBudget) {}

  void Start() {
    deadline_.Start(FROM_HERE, kBudget, this, &PackagedAcquisition::OnDeadline);
    worker_running_ = base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&LoadPlatformKeyBlocking),
        base::BindOnce(&PackagedAcquisition::OnKey, weak_.GetWeakPtr()));
    if (!worker_running_) {
      Finish(State::kRetry);
    }
  }

 private:
  bool FencesMatch() const {
    return ticket_.current() && document_current_.Run() &&
           settings::EngineRouteRevision() == route_revision_ &&
           GetStartupSession().NativeAcquisitionCurrent(
               profile_key_, attempt_, publish_generation_, recovery_);
  }

  void OnKey(PlatformKeyMaterial material) {
    worker_running_ = false;
    if (expired_ || !ticket_.current() || !document_current_.Run()) {
      Finish(State::kRetry);
      return;
    }
    if (!material.ok) {
      Finish(State::kSignIn);
      return;
    }
    GetProcessSealingCipher().Install(material.kind, std::move(material.key_id),
                                      std::move(material.key));
    auto request = GetStartupSession().PrepareOfflineGrantAttempt(profile_key_);
    if (!request.ready) {
      Finish(State::kSignIn);
      return;
    }
    publish_generation_ = request.observed_publish_generation;
    body_ = std::move(request.body);
    Send();
  }

  void Send() {
    if (expired_ || !FencesMatch() || base::TimeTicks::Now() >= stop_) {
      Finish(State::kRetry);
      return;
    }
    worker_running_ = base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&ExchangeOnce, owner_, ticket_, route_revision_, record_,
                       body_, stop_),
        base::BindOnce(&PackagedAcquisition::OnReply, weak_.GetWeakPtr()));
    if (!worker_running_) {
      Finish(State::kRetry);
      return;
    }
    if (retries_ > 0) {
      GetStartupSession().SetConnectionRetry(
          profile_key_, attempt_, static_cast<int>(retries_),
          static_cast<int>(kRetryDelays.size()));
    }
  }

  void OnReply(AttemptReply reply) {
    worker_running_ = false;
    if (expired_ || !FencesMatch() || base::TimeTicks::Now() >= stop_) {
      Finish(State::kRetry);
      return;
    }
    record_ = reply.record;
    switch (reply.result) {
      case AttemptResult::kSignIn:
        Finish(State::kSignIn);
        return;
      case AttemptResult::kSignInAgain:
        if (reply.tag) {
          RetirePackagedCredential(owner_, profile_key_, reply.tag, false,
                                   base::DoNothing());
        }
        Finish(State::kSignInAgain);
        return;
      case AttemptResult::kTerminal:
        Finish(State::kRetry);
        return;
      case AttemptResult::kTransient: {
        auto delay = PackagedRetryDelay(retries_++);
        if (delay && base::TimeTicks::Now() + *delay < stop_) {
          retry_.Start(FROM_HERE, *delay, this, &PackagedAcquisition::Send);
        } else {
          Finish(State::kRetry);
        }
        return;
      }
      case AttemptResult::kGrant:
        if (ParseGrantBody(reply.grant).kind != GrantBodyKind::kGrant) {
          Finish(State::kSignIn);
          return;
        }
        GetStartupSession().BindNativeRoute(profile_key_, route_revision_);
        GetStartupSession().CompleteGrantFetch(
            profile_key_, attempt_, publish_generation_, 200,
            std::move(reply.grant), reply.tag, base::Time::Now());
        Finish(GetStartupSession().VerifiedScope(profile_key_)
                   ? State::kIdle
                   : State::kSignIn);
        return;
    }
  }

  void OnDeadline() {
    expired_ = true;
    retry_.Stop();
    if (!worker_running_) {
      Finish(State::kRetry);
      return;
    }
    // The timed-out result cannot publish. Keep ownership until the worker
    // settles, so repeated Retry clicks cannot overlap this exchange.
    MarkState(State::kRetry);
  }

  void MarkState(State state) {
    if (ticket_.current() &&
        GetStartupSession().MatchesProfile(profile_key_, owner_.stable_id) &&
        GetStartupSession().exchange_attempt_id(profile_key_) == attempt_) {
      GetStartupSession().SetAcquisitionState(profile_key_, state);
    }
  }

  void Finish(State state) {
    auto& startup = GetStartupSession();
    if (startup.MatchesProfile(profile_key_, owner_.stable_id)) {
      MarkState(state);
      // MarkState skips a stale attempt (a key rotation bumps it without
      // touching acquisition) and a closed Feed document. Either would leave
      // Connecting with no retry. Only this acquisition can be connecting for
      // the profile (Active holds the path and a new start needs Idle), so
      // settle it as Retire does, unless a custody change has moved the
      // revision: that sign-in owns the state now.
      const bool custody_unchanged =
          ticket_.revision &&
          ticket_.revision->data.load() == ticket_.observed;
      if (custody_unchanged &&
          startup.acquisition_state(profile_key_) == State::kConnecting) {
        startup.SetAcquisitionState(profile_key_, State::kRetry);
      }
      startup.FinishExchangeAttempt(profile_key_, attempt_);
      startup.NotifyNativeAcquisitionSettled(profile_key_);
    }
    const base::FilePath path = owner_.path;
    Active().erase(path);
  }

  const CustodyOwner owner_;
  const uintptr_t profile_key_;
  const base::RepeatingCallback<bool()> document_current_;
  const CustodyTicket ticket_;
  const uint64_t route_revision_;
  const uint64_t attempt_;
  const std::string recovery_;
  const base::TimeTicks stop_;
  std::optional<base::Uuid> record_;
  uint64_t publish_generation_ = 0;
  std::string body_;
  size_t retries_ = 0;
  bool worker_running_ = false;
  bool expired_ = false;
  base::OneShotTimer deadline_;
  base::OneShotTimer retry_;
  base::WeakPtrFactory<PackagedAcquisition> weak_{this};
};

void DeliverRetirement(CustodySession session, std::string body, bool logout) {
  auto transport = credential::CreateDirectLoopbackFetchTransport();
  if (!body.empty()) {
    Post(session, *transport, kSnapshotPath, std::move(body), true);
  }
  if (logout) {
    LogoutCustodySession(session, *transport);
  }
}

}  // namespace

void ObservePackagedRoute(const CustodyOwner& owner, uintptr_t profile_key) {
  static base::NoDestructor<PackagedRouteObserver> observer;
  observer->Add(owner, profile_key);
}

std::optional<base::TimeDelta> PackagedRetryDelay(size_t retries) {
  return retries < kRetryDelays.size() ? std::optional(kRetryDelays[retries])
                                       : std::nullopt;
}

bool StartPackagedAcquisition(const CustodyOwner& owner,
                              uintptr_t profile_key,
                              scoped_refptr<CustodyLiveness> document,
                              base::RepeatingCallback<bool()> document_current,
                              bool explicit_retry) {
  auto& startup = GetStartupSession();
  ObservePackagedRoute(owner, profile_key);
  startup.RequireNativeCustody(profile_key);
  if (!document_current.Run() || Active().contains(owner.path) ||
      startup.VerifiedScope(profile_key)) {
    return false;
  }
  if (explicit_retry &&
      startup.acquisition_state(profile_key) == State::kRetry) {
    startup.SetAcquisitionState(profile_key, State::kIdle);
  }
  if (!startup.TryStartNativeAcquisition(profile_key)) {
    return false;
  }
  CustodyTicket ticket = ObserveCustody(owner);
  ticket.document = std::move(document);
  auto acquisition = std::make_unique<PackagedAcquisition>(
      owner, profile_key, std::move(ticket), std::move(document_current));
  auto* running = acquisition.get();
  Active().emplace(owner.path, std::move(acquisition));
  running->Start();
  return true;
}

void RetirePackagedCredential(const CustodyOwner& owner,
                              uintptr_t profile_key,
                              std::optional<BearerTag> expected,
                              bool logout,
                              base::OnceCallback<void(CustodyResult)> done) {
  auto& startup = GetStartupSession();
  if (!startup.MatchesProfile(profile_key, owner.stable_id)) {
    profile_key = 0;
  }
  std::string retire_body = startup.NativeRetireBody(profile_key);
  CustodyTicket ticket =
      expected ? ObserveCustody(owner) : BeginCustodyChange(owner);
  if (!expected) {
    startup.FenceNativeCredentials(profile_key);
    startup.SetAcquisitionState(profile_key, State::kSignIn);
  }
  auto replies = base::SplitOnceCallback(std::move(done));
  if (!CustodyTaskRunner(owner)->PostTaskAndReplyWithResult(
          FROM_HERE, base::BindOnce(&RetireCustody, owner, ticket, expected),
          base::BindOnce(
              [](uintptr_t profile_key, std::string stable_id,
                 CustodyTicket ticket, bool conditional,
                 std::string retire_body, bool logout,
                 base::OnceCallback<void(CustodyResult)> done,
                 CustodyRetirement result) {
                const bool retired = result.result == CustodyResult::kRetired;
                if (conditional && result.fenced_revision != 0 &&
                    ticket.revision->data.load() == result.fenced_revision &&
                    GetStartupSession().MatchesProfile(profile_key,
                                                       stable_id)) {
                  GetStartupSession().FenceNativeCredentials(profile_key);
                  GetStartupSession().SetAcquisitionState(
                      profile_key, logout ? State::kSignIn
                                          : State::kSignInAgain);
                }
                if (retired && result.previous) {
                  base::ThreadPool::PostTask(
                      FROM_HERE,
                      {base::MayBlock(), base::WithBaseSyncPrimitives()},
                      base::BindOnce(&DeliverRetirement,
                                     std::move(*result.previous),
                                     std::move(retire_body), logout));
                }
                const bool current =
                    conditional && result.fenced_revision != 0
                        ? ticket.revision->data.load() == result.fenced_revision
                        : ticket.current();
                std::move(done).Run(retired && !current ? CustodyResult::kStale
                                                        : result.result);
              },
              profile_key, owner.stable_id, ticket, expected.has_value(),
              std::move(retire_body), logout, std::move(replies.first)))) {
    std::move(replies.second).Run(CustodyResult::kFailed);
  }
}

std::optional<int> PostPackagedClaim(const CustodyOwner& owner,
                                     CustodyTicket ticket,
                                     std::string body,
                                     bool feed_first_header) {
  const uint64_t revision = settings::EngineRouteRevision();
  const auto route = PackagedRoute(revision);
  if (!ticket.current() || !route || !feed_first_header) {
    return std::nullopt;
  }
  auto session = ReadCustody(owner, route->url);
  if (!session || !ticket.current() || !PackagedRoute(revision)) {
    return std::nullopt;
  }
  auto transport = credential::CreateDirectLoopbackFetchTransport();
  const auto reply =
      Post(*session, *transport, kClaimPath, std::move(body), true);
  return reply && ticket.current() && PackagedRoute(revision)
             ? std::optional(reply->status)
             : std::nullopt;
}

std::optional<credential::InboundHttp> FetchWelcomeProfile(
    const CustodyOwner& owner,
    const CustodyTicket& ticket,
    const StartupSession::WelcomeProfileProof& proof,
    std::string_view path,
    std::optional<std::string> body) {
  constexpr std::string_view kSetupPrefix = "/api/magician/v2/server/setup/";
  constexpr std::string_view kFinishSuffix = "/finish";
  const auto route = edge::ReadSelectedSettingsEngineRoute();
  if (!ticket.current() || !route || route->revision != proof.route_revision ||
      proof.expiry <= base::Time::Now() || path.size() > 2048 ||
      (path != kWelcomeProfileCompletionPath &&
       !path.starts_with(kSetupPrefix)) ||
      (body && body->size() > 4096)) {
    return std::nullopt;
  }
  const GURL target = route->url.Resolve(path);
  const auto origin = credential::ParseApiOrigin(route->url.spec());
  if (!origin || !credential::IsTrustedApiUrl(target.spec(), *origin) ||
      (origin->host != "127.0.0.1" && origin->host != "[::1]" &&
       origin->host != "::1" && origin->host != "localhost") ||
      target.has_ref() || target.PathForRequestPiece() != path ||
      (path == kWelcomeProfileCompletionPath
           ? body.has_value()
           : (!target.path().ends_with(kFinishSuffix) ||
              (body ? target.has_query() : !target.has_query())))) {
    return std::nullopt;
  }

  if (path != kWelcomeProfileCompletionPath) {
    const auto path_only = target.path();
    if (!path_only.starts_with(kSetupPrefix) ||
        path_only.size() <= kSetupPrefix.size() + kFinishSuffix.size()) {
      return std::nullopt;
    }
    const auto setup = path_only.substr(
        kSetupPrefix.size(),
        path_only.size() - kSetupPrefix.size() - kFinishSuffix.size());
    if (setup.empty() || setup.size() > 128 ||
        setup.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRST"
                                "UVWXYZ0123456789-_") !=
            std::string_view::npos) {
      return std::nullopt;
    }
  }

  auto session = ReadCustody(owner, route->url);
  if (!session || session->expiry() <= base::Time::Now() ||
      crypto::hash::Sha256(session->bearer()) != proof.bearer_tag) {
    return std::nullopt;
  }
  const auto current = [&] {
    const auto selected = edge::ReadSelectedSettingsEngineRoute();
    return ticket.current() && selected &&
           selected->revision == route->revision &&
           selected->url == route->url &&
           session->expiry() > base::Time::Now() &&
           proof.expiry > base::Time::Now();
  };
  if (!current()) {
    return std::nullopt;
  }

  credential::OutboundHttp request;
  request.method = body ? "POST" : "GET";
  request.url = target.spec();
  request.headers = {
      {"authorization", base::StrCat({"Bearer ", session->bearer()})},
      {"X-Magican-Welcome-Profile", proof.profile_nonce},
      {"X-Magican-Welcome-Process", proof.process_nonce},
      {"X-Magican-Welcome-Epoch", base::NumberToString(proof.browser_epoch)}};
  if (body) {
    request.headers.emplace_back("content-type", "application/json");
    request.body = std::move(*body);
    request.has_body = true;
  }
  auto transport = credential::CreateDirectLoopbackUrlSessionTransport();
  if (!transport) {
    std::ranges::fill(request.headers.front().second, '\0');
    return std::nullopt;
  }
  auto response = transport->Send(request);
  std::ranges::fill(request.headers.front().second, '\0');
  if (!response || !current() || response->body.size() > 64 * 1024) {
    return std::nullopt;
  }
  if (response->status == 200) {
    // Older engines ignore the proof headers and may return a scope-wide
    // completion. Only an explicit profile-scoped receipt can be displayed.
    const auto payload =
        base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
    const auto* completed = payload ? payload->Find("completed_at") : nullptr;
    const bool no_completion = path == kWelcomeProfileCompletionPath &&
                               completed && completed->is_none() &&
                               payload->size() == 1;
    if (!payload ||
        (!no_completion && payload->FindBool("profile_bound") != true)) {
      return std::nullopt;
    }
  }
  return std::move(*response);
}

}  // namespace magican::startup
