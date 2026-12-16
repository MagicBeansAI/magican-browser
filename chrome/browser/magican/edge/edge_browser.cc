// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_browser.h"

#include <algorithm>
#include <map>
#include <limits>
#include <optional>
#include <utility>

#include "base/check.h"
#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/task/thread_pool.h"
#include "build/build_config.h"
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/browser/magican/common/headless_gate.h"
#include "chrome/browser/magican/edge/edge_host.h"
#include "chrome/browser/magican/credential/credential_edge.h"
#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/credential/credential_mac.h"
#endif
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/host/token_files.h"
#include "chrome/browser/magican/sync/magican_sync_pipe_access.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_manager_observer.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "url/origin.h"

namespace magican::edge {

bool EdgeBrowserPlatform::BrowserSelected() const {
  return false;
}

namespace {

base::RepeatingCallback<std::vector<EdgeSyncPipeAccess>()>& TestRoster() {
  static base::NoDestructor<
      base::RepeatingCallback<std::vector<EdgeSyncPipeAccess>()>> provider;
  return *provider;
}

class SelectionAuthority : public base::RefCountedThreadSafe<SelectionAuthority> {
 public:
  base::Lock lock;
  uint64_t revision GUARDED_BY(lock) = 0;
 private:
  friend class base::RefCountedThreadSafe<SelectionAuthority>;
  ~SelectionAuthority() = default;
};

std::map<base::FilePath, scoped_refptr<SelectionAuthority>>& SelectionRevisions() {
  static base::NoDestructor<std::map<base::FilePath, scoped_refptr<SelectionAuthority>>> revisions;
  return *revisions;
}

scoped_refptr<SelectionAuthority> AuthorityFor(Profile& profile) {
  auto& authority = SelectionRevisions()[profile.GetPath()];
  if (!authority)
    authority = base::MakeRefCounted<SelectionAuthority>();
  return authority;
}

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
    const bool same_installation =
        pipe_target_ && pipe_target_->server_id == target->server_id;
    StopIroh(profile, same_installation);
    pipe_target_ = *target;
    pipe_pending_ = true;
    GetPipeSupervisor().Open(
        std::move(*target),
        base::BindRepeating(&EdgeBrowser::OnPipeRoute, base::Unretained(this)));
    return {};
  }

  void StopIroh(Profile& profile, bool same_installation_refresh = false) {
    if (profile_ != &profile) {
      return;
    }
    auto retired = RetireIrohPipe(same_installation_refresh);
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

  std::vector<EdgeSyncPipeAccess> LiveSyncPipeAccesses() {
    EnsureWorkspacePipes();
    std::vector<EdgeSyncPipeAccess> result;
    if (auto primary = SyncPipeAccess())
      result.push_back(std::move(*primary));
    for (const auto& [key, route] : workspace_pipes_) {
      if (!route->access || !route->access->lease || !route->access->lease->IsLive())
        continue;
      if (std::ranges::none_of(result, [&](const auto& existing) {
            return existing.principal == route->access->principal &&
                   existing.engine_origin == route->access->engine_origin &&
                   existing.workspace == route->access->workspace &&
                   existing.device_id == route->access->device_id &&
                   existing.lease &&
                   existing.lease->server_id() == route->access->lease->server_id() &&
                   existing.lease->peer_node_id() == route->access->lease->peer_node_id();
          }))
        result.push_back(*route->access);
    }
    return result;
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
  struct WorkspacePipe {
    WorkspacePipe(base::DictValue value, uint64_t token)
        : record(std::move(value)), serial(token) {}
    ~WorkspacePipe() {
      weak_factory.InvalidateWeakPtrs();
      if (supervisor)
        supervisor->Stop();
      if (access)
        std::fill(access->bearer.begin(), access->bearer.end(), '\0');
    }
    void Fail() {
      failed = true;
      retry_after = base::TimeTicks::Now() + base::Seconds(5);
    }
    base::DictValue record;
    uint64_t serial;
    bool failed = false;
    base::TimeTicks retry_after;
    std::unique_ptr<iroh::PipeSupervisor> supervisor;
    std::optional<iroh::PipeTarget> target;
    std::optional<EdgeSyncPipeAccess> access;
    base::WeakPtrFactory<WorkspacePipe> weak_factory{this};
  };

  void EnsureWorkspacePipes() {
    if (!profile_ || !platform_ || !service_ || terminating_ || !BrowserSelected()) {
      workspace_pipes_.clear();
      return;
    }
    const auto status = service_->GetStatus();
    if (!status.owner || status.origin.is_empty()) {
      workspace_pipes_.clear();
      return;
    }
    const auto& records = profile_->GetPrefs()->GetDict(prefs::kMagicanEdgeIrohSelection);
    std::erase_if(workspace_pipes_, [&](const auto& entry) {
      const auto* current = records.FindDict(entry.first);
      return (entry.second->failed && base::TimeTicks::Now() >= entry.second->retry_after) ||
             !current || *current != entry.second->record;
    });
    // New selections become eligible only after the setup owner's pending
    // credential and preference commits have completed. Existing live pipes
    // remain available while another Workspace is being paired.
    if (status.working)
      return;
    std::vector<std::pair<std::string, base::DictValue>> start;
    const auto origin = credential::ParseApiOrigin(status.origin.spec());
    if (!origin)
      return;
    for (const auto& entry : records) {
      const auto* record = entry.second.GetIfDict();
      const auto* principal = record ? record->FindString("principal") : nullptr;
      const auto* workspace = record ? record->FindString("workspace") : nullptr;
      const auto* saved_origin = record ? record->FindString("origin") : nullptr;
      const auto* owner = record ? record->FindString("owner") : nullptr;
      if (!record || !principal || !workspace || !saved_origin || !owner ||
          *saved_origin != status.origin.spec() || *owner != profile_->GetPath().AsUTF8Unsafe() ||
          entry.first != credential::EdgeWorkspaceKeychainAccount(*origin, *principal, *workspace) ||
          workspace_pipes_.contains(entry.first))
        continue;
      if (workspace_pipes_.size() + start.size() >= 64)
        break;
      start.emplace_back(entry.first, record->Clone());
    }
    for (auto& [key, record] : start) {
      const auto serial = ++workspace_pipe_serial_;
      const auto principal = *record.FindString("principal");
      const auto workspace = *record.FindString("workspace");
      workspace_pipes_.emplace(key, std::make_unique<WorkspacePipe>(std::move(record), serial));
      platform_->ReadAuthorizedEdgeWorkspaceProfile(
          status.origin, principal, workspace,
          base::BindOnce(&EdgeBrowser::OnWorkspaceCredential,
                         weak_factory_.GetWeakPtr(), key, serial, status.origin));
    }
  }

  void OnWorkspaceCredential(std::string key, uint64_t serial, GURL origin,
                             std::optional<std::string> encoded) {
    const auto it = workspace_pipes_.find(key);
    if (it == workspace_pipes_.end() || it->second->serial != serial ||
        !profile_ || !service_ || !platform_ || !BrowserSelected() ||
        !service_->GetStatus().owner || service_->GetStatus().origin != origin) {
      if (encoded)
        std::fill(encoded->begin(), encoded->end(), '\0');
      return;
    }
    auto& route = *it->second;
    auto decoded = encoded ? credential::DecodeEdgeProfileForTransport(origin, *encoded)
                           : std::nullopt;
    if (encoded)
      std::fill(encoded->begin(), encoded->end(), '\0');
    const auto* principal = route.record.FindString("principal");
    const auto* workspace = route.record.FindString("workspace");
    const auto* device = route.record.FindString("device_id");
    if (!decoded || !principal || !workspace || !device ||
        decoded->principal != *principal || decoded->workspace != *workspace ||
        decoded->device_id != *device) {
      if (decoded)
        std::fill(decoded->bearer.begin(), decoded->bearer.end(), '\0');
      route.Fail();
      return;
    }
    EdgePairingKey pairing(origin, decoded->workspace, decoded->device_id, decoded->bearer);
    auto target = OpenEdgePipeTargetForOwner(route.record, pairing, decoded->principal,
                                             profile_->GetPath());
    if (!target) {
      std::fill(decoded->bearer.begin(), decoded->bearer.end(), '\0');
      route.Fail();
      return;
    }
    EdgeSyncPipeAccess access;
    access.engine_origin = origin;
    access.owner_profile_path = profile_->GetPath();
    access.principal = decoded->principal;
    access.workspace = decoded->workspace;
    access.device_id = decoded->device_id;
    access.bearer = std::move(decoded->bearer);
    for (auto& header : decoded->outer_headers)
      std::fill(header.second.begin(), header.second.end(), '\0');
    route.access = access;
    std::fill(access.bearer.begin(), access.bearer.end(), '\0');
    route.target = *target;
    route.supervisor = std::make_unique<iroh::PipeSupervisor>();
    route.supervisor->Open(std::move(*target), base::BindRepeating(
        [](base::WeakPtr<EdgeBrowser> browser, base::WeakPtr<WorkspacePipe> active,
           const std::string& key, uint64_t serial,
           scoped_refptr<iroh::VerifiedPipeLease> lease, std::string error) {
          if (browser && active)
            browser->OnWorkspaceRoute(key, serial, std::move(lease), std::move(error));
        }, weak_factory_.GetWeakPtr(), route.weak_factory.GetWeakPtr(), key, serial));
  }

  void OnWorkspaceRoute(const std::string& key, uint64_t serial,
                        scoped_refptr<iroh::VerifiedPipeLease> lease,
                        std::string /*error*/) {
    const auto it = workspace_pipes_.find(key);
    if (it == workspace_pipes_.end() || it->second->serial != serial)
      return;
    auto& route = *it->second;
    if (!profile_ || !service_ || !BrowserSelected() || !service_->GetStatus().owner ||
        !route.access || !route.target || !lease ||
        !LeaseMatchesEdgeTarget(*lease, *route.target)) {
      route.Fail();
      if (route.access)
        route.access->lease.reset();
      return;
    }
    route.access->lease = std::move(lease);
  }

  void Select(Profile* profile) {
    if (profile_ || !profile || !profile->IsRegularProfile() ||
        profile->IsOffTheRecord()) {
      return;
    }
    profile_ = profile;
    profile_observation_.Observe(profile);
    workspace_selection_observation_.Init(profile->GetPrefs());
    workspace_selection_observation_.Add(
        prefs::kMagicanEdgeIrohSelection,
        base::BindRepeating(&EdgeBrowser::EnsureWorkspacePipes, base::Unretained(this)));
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

  scoped_refptr<iroh::VerifiedPipeLease> RetireIrohPipe(
      bool same_installation_refresh = false) {
    // The caller keeps the reservation while Edge is reconfigured.
    if (profile_ && pipe_target_ && !same_installation_refresh)
      InvalidateSelectedInstallation(*profile_);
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
    EnsureWorkspacePipes();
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
    workspace_selection_observation_.RemoveAll();
    workspace_pipes_.clear();
    weak_factory_.InvalidateWeakPtrs();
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
  std::map<std::string, std::unique_ptr<WorkspacePipe>> workspace_pipes_;
  uint64_t workspace_pipe_serial_ = 0;
  PrefChangeRegistrar workspace_selection_observation_;
  base::ScopedObservation<ProfileManager, ProfileManagerObserver>
      manager_observation_{this};
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{this};
  base::WeakPtrFactory<EdgeBrowser> weak_factory_{this};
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
                candidate.principal == scope->principal &&
                candidate.engine_origin.spec() == scope->origin &&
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

std::optional<EdgeSyncPipeAccess> GetSelectedSyncPipeAccess(Profile& profile) {
  if (TestRoster()) {
    auto accesses = TestRoster().Run();
    auto it = std::ranges::find_if(accesses, [&](const auto& access) {
      return access.owner_profile_path == profile.GetPath();
    });
    return it == accesses.end() ? std::nullopt : std::make_optional(*it);
  }
  auto* service = GetEdgeSettingsService(profile);
  return service ? service->GetSyncPipeAccess() : std::nullopt;
}

SelectedInstallationVersion SelectedInstallationRevision(Profile& profile) {
  auto authority = AuthorityFor(profile);
  base::AutoLock lock(authority->lock);
#if BUILDFLAG(IS_MAC)
  return {authority->revision, settings::EngineRouteRevision(),
          credential::EngineSessionGeneration()};
#else
  return {authority->revision, settings::EngineRouteRevision(), 1};
#endif
}

void InvalidateSelectedInstallation(Profile& profile) {
  auto authority = AuthorityFor(profile);
  base::AutoLock lock(authority->lock);
  CHECK_NE(authority->revision, std::numeric_limits<uint64_t>::max());
  ++authority->revision;
}

base::RepeatingCallback<bool(base::OnceCallback<bool()>)>
MakeSelectedInstallationCommitFence(Profile& profile,
                                    SelectedInstallationVersion expected) {
  return base::BindRepeating(
      [](scoped_refptr<SelectionAuthority> authority,
         SelectedInstallationVersion expected, base::OnceCallback<bool()> commit) {
        base::AutoTryLock settings_lock(settings::SettingsWriteLock());
        if (!settings_lock.is_acquired() ||
            settings::EngineRouteRevision() != expected.route)
          return false;
        auto guarded = base::BindOnce(
                [](scoped_refptr<SelectionAuthority> authority,
                   uint64_t revision, base::OnceCallback<bool()> commit) {
                  base::AutoTryLock lock(authority->lock);
                  if (!lock.is_acquired() || authority->revision != revision)
                    return false;
                  return std::move(commit).Run();
                }, authority, expected.installation, std::move(commit));
#if BUILDFLAG(IS_MAC)
        return credential::RunIfEngineSessionCurrent(expected.session,
                                                     std::move(guarded));
#else
        return expected.session == 1 && std::move(guarded).Run();
#endif
      }, AuthorityFor(profile), expected);
}

std::vector<EdgeSyncPipeAccess> GetLiveSyncPipeAccesses() {
  if (TestRoster())
    return TestRoster().Run();
  return BrowserState().LiveSyncPipeAccesses();
}

base::ScopedClosureRunner OverrideLiveSyncPipeAccessesForTesting(
    base::RepeatingCallback<std::vector<EdgeSyncPipeAccess>()> provider) {
  CHECK(provider);
  CHECK(!TestRoster());
  TestRoster() = std::move(provider);
  return base::ScopedClosureRunner(base::BindOnce([] { TestRoster().Reset(); }));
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
