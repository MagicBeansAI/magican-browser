// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_browser.h"

#include <optional>
#include <utility>

#include "base/check.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/browser/magican/common/headless_gate.h"
#include "chrome/browser/magican/edge/edge_host.h"
#include "chrome/browser/magican/host/token_files.h"
#include "chrome/browser/magican/sync/magican_sync_pipe_access.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_manager_observer.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "url/origin.h"

namespace magican::edge {

bool EdgeBrowserPlatform::BrowserSelected() const {
  return false;
}

namespace {

class EdgeBrowser final : public ProfileManagerObserver,
                          public ProfileObserver {
 public:
  EdgeBrowser();
  ~EdgeBrowser() override;

  void Start(ProfileManager& profiles) {
    if (manager_observation_.IsObserving() || terminating_) {
      return;
    }
    shutdown_ = browser_shutdown::AddAppTerminatingCallback(
        base::BindOnce(&EdgeBrowser::Stop, base::Unretained(this)));
    manager_observation_.Observe(&profiles);
    Select(ProfileManager::GetLastUsedProfileIfLoaded());
  }

  void Register(std::unique_ptr<EdgeBrowserPlatform> platform) {
    if (!platform_ && !terminating_) {
      platform_ = std::move(platform);
      if (manager_observation_.IsObserving()) {
        Select(ProfileManager::GetLastUsedProfileIfLoaded());
      }
      InstallService();
    }
  }

  bool terminating() const { return terminating_; }
  Profile* selected_profile() const { return profile_; }

  EdgeService* ServiceFor(Profile& profile) {
    if (profile_ != &profile) {
      return nullptr;
    }
    ApplyPendingTicket();
    return service_.get();
  }

  bool BrowserSelected() const {
    return platform_ && platform_->BrowserSelected();
  }

  void GetIrohIdentity(Profile& profile,
                       bool provision,
                       iroh::PipeSupervisor::IdentityReply reply) {
    if (terminating_ || profile_ != &profile || !BrowserSelected()) {
      std::move(reply).Run({}, "helper_unavailable");
      return;
    }
    GetPipeSupervisor().GetIdentity(provision, std::move(reply));
  }

  base::expected<void, iroh::PipeReachError> RefreshIroh(
      Profile& profile,
      const base::DictValue& reach,
      const iroh::PipePairingPin& pairing) {
    if (terminating_ || profile_ != &profile || !BrowserSelected()) {
      return base::unexpected(iroh::PipeReachError::kUnavailable);
    }
    auto target = iroh::TargetForPairedReach(reach, pairing);
    if (!target.has_value()) {
      StopIroh(profile);
      return base::unexpected(target.error());
    }
    if (pipe_target_ == *target && (pipe_pending_ || PipeLease(profile))) {
      return {};
    }
    StopIroh(profile);
    pipe_target_ = *target;
    pipe_pending_ = true;
    GetPipeSupervisor().Open(
        std::move(*target),
        base::BindRepeating(&EdgeBrowser::OnPipeRoute, base::Unretained(this)));
    return {};
  }

  void StopIroh(Profile& profile) {
    if (profile_ != &profile) {
      return;
    }
    auto retired = RetireIrohPipe();
    if (!terminating_) {
      Configure();
    }
  }

  std::optional<EdgeSyncPipeAccess> SyncPipeAccess() const {
    if (!profile_ || !service_ || !PipeLease(*profile_)) {
      return std::nullopt;
    }
    auto access = service_->GetSyncPipeAccess();
    if (access) {
      access->owner_profile_path = profile_->GetPath();
    }
    return access;
  }

  scoped_refptr<iroh::VerifiedPipeLease> PipeLease(Profile& profile) const {
    if (profile_ != &profile || !BrowserSelected() || !pipe_lease_ ||
        !pipe_lease_->IsLive()) {
      return nullptr;
    }
    return pipe_lease_;
  }

  void OfferTicket(EnrollmentTicket ticket) {
    if (!pending_ticket_ && !terminating_) {
      pending_ticket_ = std::move(ticket);
      ApplyPendingTicket();
    }
  }

 private:
  void Select(Profile* profile) {
    if (profile_ || !profile || !profile->IsRegularProfile() ||
        profile->IsOffTheRecord()) {
      return;
    }
    profile_ = profile;
    profile_observation_.Observe(profile);
    InstallService();
  }

  void OnProfileAdded(Profile*) override {
    Select(ProfileManager::GetLastUsedProfileIfLoaded());
  }

  void OnProfileMarkedForPermanentDeletion(Profile* profile) override {
    if (profile == profile_) {
      Stop();
    }
  }

  void OnProfileWillBeDestroyed(Profile* profile) override { Stop(); }
  void OnProfileManagerDestroying() override { Stop(); }

  iroh::PipeSupervisor& GetPipeSupervisor() {
    if (!pipe_supervisor_) {
      pipe_supervisor_ = std::make_unique<iroh::PipeSupervisor>();
    }
    return *pipe_supervisor_;
  }

  scoped_refptr<iroh::VerifiedPipeLease> RetireIrohPipe() {
    // The caller keeps the reservation while Edge is reconfigured.
    auto retired = std::move(pipe_lease_);
    pipe_target_.reset();
    pipe_pending_ = false;
    if (pipe_supervisor_) {
      pipe_supervisor_->Stop();
    }
    return retired;
  }

  void OnPipeRoute(scoped_refptr<iroh::VerifiedPipeLease> lease,
                   std::string /*error*/) {
    if (!pipe_target_) {
      return;
    }
    pipe_pending_ = false;
    pipe_lease_ = std::move(lease);
    if (!terminating_) {
      Configure();
      if (!pipe_lease_ && service_) {
        service_->ReportIrohRouteUnavailable();
      }
    }
  }

  void InstallService() {
    if (!service_ && profile_ && platform_) {
      service_ = CreateEdgeServiceForProfile(*profile_, *platform_);
      if (service_) {
        changed_ = platform_->WatchEdgeConfiguration(
            *profile_, base::BindRepeating(&EdgeBrowser::Configure,
                                           base::Unretained(this)));
        Configure();
      }
    }
  }

  void Configure() {
    auto retired =
        pipe_target_ && !BrowserSelected() ? RetireIrohPipe() : nullptr;
    if (!service_) {
      return;
    }
    auto config = platform_->GetEdgeConfiguration(*profile_);
    if (config) {
      config->pipe_lease = PipeLease(*profile_);
    }
    service_->Configure(std::move(config));
    ApplyPendingTicket();
  }

  void ApplyPendingTicket() {
    if (!pending_ticket_ || !service_) {
      return;
    }
    const auto status = service_->GetStatus();
    if (status.origin.is_empty() || status.working) {
      return;
    }
    if (status.origin == pending_ticket_->origin && status.owner &&
        (!status.enrolled || service_->HasPendingWorkspaceEnrollment()) &&
        !status.confirmation_pending) {
      service_->StageEnrollment(std::move(*pending_ticket_));
    }
    pending_ticket_.reset();
  }

  void Stop() {
    terminating_ = true;
    pending_ticket_.reset();
    changed_ = {};
    auto retired = RetireIrohPipe();
    service_.reset();
    pipe_supervisor_.reset();
    profile_observation_.Reset();
    manager_observation_.Reset();
    profile_ = nullptr;
    // Service callbacks use weak pointers. Destroy it first, then stop
    // profile observations and sampling owned by the platform.
    platform_.reset();
  }

  bool terminating_ = false;
  raw_ptr<Profile> profile_ = nullptr;
  std::unique_ptr<EdgeBrowserPlatform> platform_;
  std::unique_ptr<EdgeService> service_;
  std::unique_ptr<iroh::PipeSupervisor> pipe_supervisor_;
  std::optional<iroh::PipeTarget> pipe_target_;
  scoped_refptr<iroh::VerifiedPipeLease> pipe_lease_;
  bool pipe_pending_ = false;
  std::optional<EnrollmentTicket> pending_ticket_;
  base::CallbackListSubscription changed_;
  base::CallbackListSubscription shutdown_;
  base::ScopedObservation<ProfileManager, ProfileManagerObserver>
      manager_observation_{this};
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{this};
};

EdgeBrowser::EdgeBrowser() = default;
EdgeBrowser::~EdgeBrowser() = default;

EdgeBrowser* browser_for_testing = nullptr;

EdgeBrowser& BrowserState() {
  if (browser_for_testing) {
    return *browser_for_testing;
  }
  static base::NoDestructor<EdgeBrowser> state;
  return *state;
}

}  // namespace

void RegisterEdgeBrowserPlatform(
    std::unique_ptr<EdgeBrowserPlatform> platform) {
  BrowserState().Register(std::move(platform));
}

void MaybeStartEdgeBrowser(ProfileManager& profiles) {
  // T5: the Edge worker, its iroh pipe and its enrollment are the user's
  // own browser's. Without Start no profile is selected, so the platform
  // RegisterEdgeBrowserPlatform installed makes no service either.
  if (SkipDesktopSingletonWhenHeadless("edge")) {
    return;
  }
  BrowserState().Start(profiles);
  // Profile sync reaches a remote hub over this pairing's device pipe.
  sync::SetSyncPipeAccessProvider(
      base::BindRepeating([](const std::optional<sync::SyncPipeScope>& scope)
                              -> std::optional<sync::SyncPipeAccess> {
        std::optional<EdgeSyncPipeAccess> edge_access;
        if (scope) {
          // Scope is selected when this local sync profile is staged. Never
          // substitute another Workspace's credential for an unavailable one.
          for (auto& candidate : GetLiveSyncPipeAccesses()) {
            if (candidate.lease && candidate.lease->IsLive() &&
                candidate.owner_profile_path.AsUTF8Unsafe() == scope->owner &&
                candidate.workspace == scope->workspace &&
                candidate.device_id == scope->device &&
                candidate.lease->server_id() == scope->server &&
                candidate.lease->peer_node_id() == scope->peer) {
              edge_access = std::move(candidate);
              break;
            }
          }
        } else {
          // Preserve pre-scoped joins until they are migrated by setup.
          edge_access = GetSyncPipeAccess();
        }
        if (!edge_access) {
          return std::nullopt;
        }
        sync::SyncPipeAccess access;
        access.lease = edge_access->lease;
        access.device_id = edge_access->device_id;
        access.bearer = edge_access->bearer;
        return access;
      }));
}

base::ScopedClosureRunner OverrideEdgeBrowserForTesting(
    ProfileManager& profiles,
    std::unique_ptr<EdgeBrowserPlatform> platform) {
  CHECK(!browser_for_testing);
  auto state = std::make_unique<EdgeBrowser>();
  browser_for_testing = state.get();
  state->Register(std::move(platform));
  state->Start(profiles);
  return base::ScopedClosureRunner(base::BindOnce(
      [](std::unique_ptr<EdgeBrowser>) { browser_for_testing = nullptr; },
      std::move(state)));
}

EdgeService* GetEdgeSettingsService(Profile& profile) {
  return BrowserState().ServiceFor(profile);
}

void GetIrohDeviceIdentity(Profile& profile,
                           bool provision,
                           iroh::PipeSupervisor::IdentityReply reply) {
  BrowserState().GetIrohIdentity(profile, provision, std::move(reply));
}

base::expected<void, iroh::PipeReachError> RefreshSelectedIrohPipe(
    Profile& profile,
    const base::DictValue& authenticated_reach,
    const iroh::PipePairingPin& pairing) {
  return BrowserState().RefreshIroh(profile, authenticated_reach, pairing);
}

void StopSelectedIrohPipe(Profile& profile) {
  BrowserState().StopIroh(profile);
}

scoped_refptr<iroh::VerifiedPipeLease> GetSelectedIrohPipeLease(
    Profile& profile) {
  return BrowserState().PipeLease(profile);
}

std::optional<EdgeSyncPipeAccess> GetSyncPipeAccess() {
  return BrowserState().SyncPipeAccess();
}

std::vector<EdgeSyncPipeAccess> GetLiveSyncPipeAccesses() {
  std::vector<EdgeSyncPipeAccess> accesses;
  if (auto access = BrowserState().SyncPipeAccess()) {
    accesses.push_back(std::move(*access));
  }
  return accesses;
}

base::DictValue GetPublicEdgeStatus(Profile& profile) {
  auto* service = GetEdgeSettingsService(profile);
  if (service) {
    service->RefreshRouteAdvertisement();
  }
  const auto status = service ? service->GetStatus() : EdgeService::Status{};
  base::ListValue advertised_routes;
  if (status.lan_advertised) {
    advertised_routes.Append("lan");
  }
  if (status.https_advertised) {
    advertised_routes.Append("https");
  }
  // Only a route this browser can open is offered.
  if (EdgeService::PeerRouteSelectable(status)) {
    advertised_routes.Append("peer");
  }
  const bool browser_selected = BrowserState().BrowserSelected();
  return base::DictValue()
      .Set("ok", true)
      .Set("origin", status.origin.spec())
      .Set("browserSelected", browser_selected)
      .Set("owner", status.owner)
      .Set("enrolled", status.enrolled)
      .Set("remoteBrowserControlAllowed", status.remote_browser_control_allowed)
      .Set("connected", status.connected)
      .Set("irohSelected", status.iroh_selected)
      .Set("advertisedRoutes", std::move(advertised_routes))
      .Set("pending", status.confirmation_pending)
      .Set("working", status.working)
      .Set("message", browser_selected && !service
                          ? "Edge is managed by another browser profile."
                          : status.message);
}

bool RouteEdgeEnrollmentFromOs(
    const GURL& link,
    base::OnceCallback<void(bool browser_owned, Profile*)> done,
    std::optional<base::WeakPtr<Profile>> required_profile) {
  auto ticket = ParseEnrollmentLink(link);
  if (!ticket) {
    return false;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock()}, base::BindOnce([] {
        return BrowserEdgeSelected(host::ResolveGatewayRuntimeRoot());
      }),
      base::BindOnce(
          [](EnrollmentTicket ticket,
             base::OnceCallback<void(bool, Profile*)> done,
             std::optional<base::WeakPtr<Profile>> required_profile,
             bool owner) {
            if (BrowserState().terminating()) {
              return;
            }
            Profile* selected = BrowserState().selected_profile();
            if (required_profile &&
                (!*required_profile || required_profile->get() != selected)) {
              return;
            }
            if (owner) {
              BrowserState().OfferTicket(std::move(ticket));
            }
            std::move(done).Run(owner, selected);
          },
          std::move(*ticket), std::move(done), std::move(required_profile)));
  return true;
}

PageEnrollmentRoute RouteEdgeEnrollmentFromPage(Profile& profile,
                                                const GURL& link,
                                                const url::Origin* origin) {
  auto ticket = ParseEnrollmentLink(link);
  if (!ticket) {
    return PageEnrollmentRoute::kPassThrough;
  }
  EdgeService* service = GetEdgeSettingsService(profile);
  if (!service || !service->GetStatus().owner) {
    return PageEnrollmentRoute::kPassThrough;
  }
  if (!origin || origin->opaque() || origin->GetURL() != ticket->origin ||
      service->GetStatus().origin != ticket->origin) {
    return PageEnrollmentRoute::kDiscard;
  }
  BrowserState().OfferTicket(std::move(*ticket));
  return PageEnrollmentRoute::kShowSetup;
}

}  // namespace magican::edge
