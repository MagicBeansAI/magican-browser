// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_routes.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "chrome/browser/magican/sync/magican_sync_cycle_reporter.h"
#include "chrome/browser/magican/sync/magican_sync_endpoint.h"
#include "content/public/browser/browser_thread.h"
#include "content/public/browser/network_service_instance.h"
#include "net/http/http_status_code.h"
#include "net/proxy_resolution/proxy_config_with_annotation.h"
#include "services/cert_verifier/public/mojom/cert_verifier_service_factory.mojom.h"
#include "services/network/public/cpp/cross_thread_pending_shared_url_loader_factory.h"
#include "services/network/public/cpp/originating_process_id.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/wrapper_shared_url_loader_factory.h"
#include "services/network/public/mojom/network_service.mojom.h"
#include "services/network/public/mojom/url_loader_factory.mojom.h"
#include "url/origin.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/iroh/pipe_supervisor.h"  // nogncheck
#include "chrome/browser/magican/sync/magican_sync_pipe_access.h"
#endif

namespace magican::sync {

namespace {

// The hub's command route (magician-api browser_sync), the same on loopback
// and on the device pipe.
constexpr char kCommandPathPrefix[] = "/api/magician/v2/browser-sync/";
constexpr char kCommandPathSuffix[] = "/command/";
// The device pipe's per-request device check (verify_device_pipe_middleware).
constexpr char kDeviceIdHeader[] = "X-Magician-Device-Id";

}  // namespace

// The resolved route. Replaced on the UI thread only, so `factory` is only
// ever released there.
struct MagicanSyncRoutes::Route {
  GURL origin;
  std::string authorization;
  std::string device_id;
  scoped_refptr<network::SharedURLLoaderFactory> factory;
#if BUILDFLAG(IS_MAC)
  scoped_refptr<iroh::VerifiedPipeLease> lease;
#endif
};

MagicanSyncRoutes::Request::Request() = default;
MagicanSyncRoutes::Request::Request(Request&&) = default;
MagicanSyncRoutes::Request& MagicanSyncRoutes::Request::operator=(Request&&) =
    default;
MagicanSyncRoutes::Request::~Request() = default;

MagicanSyncRoutes::Network::Network() = default;
MagicanSyncRoutes::Network::~Network() = default;

MagicanSyncRoutes::MagicanSyncRoutes(SyncSettings settings)
    : base::RefCountedDeleteOnSequence<MagicanSyncRoutes>(
          content::GetUIThreadTaskRunner({})),
      settings_(std::move(settings)),
      ui_task_runner_(content::GetUIThreadTaskRunner({})) {}

MagicanSyncRoutes::~MagicanSyncRoutes() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(ui_sequence_checker_);
  base::AutoLock lock(lock_);
  route_.reset();
}

void MagicanSyncRoutes::Refresh() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(ui_sequence_checker_);
  {
    base::AutoLock lock(lock_);
    refresh_posted_ = false;
  }
  if (settings_.route == SyncRoute::kLocal && !endpoint_subscription_) {
    endpoint_subscription_ = AddLocalSyncEndpointObserver(base::BindRepeating(
        &MagicanSyncRoutes::Refresh, weak_factory_.GetWeakPtr()));
  }

  auto next = std::make_unique<Route>();
  // The network generation: 0 is "no route"; the local route has one network
  // for the run, the pipe one per lease generation.
  uint64_t generation = 0;
  switch (settings_.route) {
    case SyncRoute::kLocal: {
      std::optional<LocalSyncEndpoint> endpoint = GetLocalSyncEndpoint();
      if (endpoint) {
        next->origin = endpoint->origin;
        next->authorization = base::StrCat({"Bearer ", endpoint->token});
        generation = 1;
      }
      break;
    }
    case SyncRoute::kPipe: {
#if BUILDFLAG(IS_MAC)
      std::optional<SyncPipeAccess> access = GetSyncPipeAccess(settings_.pipe_scope);
      if (access && access->lease && access->lease->IsLive()) {
        next->origin = access->lease->effective_origin();
        next->authorization = base::StrCat({"Bearer ", access->bearer});
        next->device_id = access->device_id;
        next->lease = access->lease;
        generation = access->lease->generation() + 1;
      }
#endif
      break;
    }
  }

  if (generation == 0) {
    next.reset();
    if (network_) {
      RetireNetwork(std::move(network_));
    }
    network_generation_ = 0;
  } else {
    if (!network_ || network_generation_ != generation
#if BUILDFLAG(IS_MAC)
        || network_->lease != next->lease
#endif
    ) {
      if (network_) {
        RetireNetwork(std::move(network_));
      }
      network_ = CreateNetwork();
#if BUILDFLAG(IS_MAC)
      network_->lease = next->lease;
#endif
      network_generation_ = generation;
    }
    next->factory = network_->cross_thread_factory;
  }

  {
    base::AutoLock lock(lock_);
    if (!!route_ != !!next || (route_ && next &&
                               (route_->origin != next->origin ||
                                route_->authorization != next->authorization ||
                                route_->device_id != next->device_id ||
                                route_->factory != next->factory))) {
      ++route_revision_;
    }
    route_.swap(next);
  }
  // `next` now holds the previous route; it is released here, on UI.
}

namespace {

// Registry and long-poll paths the settings page and the nudge may request.
// The command path stays on TakeRequest(), which the sync engine uses.
bool IsAllowedBrowserSyncPath(std::string_view path) {
  // The cycle reporter's device route: one exact path, recorded by the
  // engine's direct-loopback branch for this Mac's own Desktop device
  // record. Exact equality, so no other path rides it.
  if (path == kSyncCompletedPath) {
    return true;
  }
  constexpr std::string_view kPrefix = "/api/magician/v2/browser-sync/";
  if (!path.starts_with(kPrefix) || path.find('\\') != std::string_view::npos ||
      path.find("..") != std::string_view::npos ||
      path.find('\r') != std::string_view::npos ||
      path.find('\n') != std::string_view::npos ||
      path.find('#') != std::string_view::npos ||
      path.find('@') != std::string_view::npos ||
      path.find(' ') != std::string_view::npos) {
    return false;
  }
  const std::string_view rest = path.substr(kPrefix.size());
  const size_t query_at = rest.find('?');
  const std::string_view path_only = rest.substr(0, query_at);
  const std::string_view query =
      query_at == std::string_view::npos ? std::string_view()
                                         : rest.substr(query_at + 1);
  if (rest == "join-offer") {
    return true;
  }
  if (path_only == "profiles") {
    return query.empty();
  }
  const size_t slash = path_only.find('/');
  if (slash == std::string_view::npos) {
    return false;
  }
  const std::string_view id = path_only.substr(0, slash);
  const std::string_view action = path_only.substr(slash + 1);
  if (!IsValidSyncProfileId(id)) {
    return false;
  }
  if (action == "join" || action == "leave" || action == "history-memory" ||
      action == "history-source") {
    return query.empty();
  }
  if (action != "wait" || !query.starts_with("since=")) {
    return false;
  }
  const std::string_view since = query.substr(6);
  // A non-negative integer that fits in an int64, including 0.
  if (since.empty() || since.size() > 18) {
    return false;
  }
  for (const char c : since) {
    if (!base::IsAsciiDigit(c)) {
      return false;
    }
  }
  return true;
}

}  // namespace

std::optional<MagicanSyncRoutes::Request> MagicanSyncRoutes::TakeLocked(
    std::string_view path) {
  if (!route_ || !route_->factory) {
    PostRefreshLocked();
    return std::nullopt;
  }
#if BUILDFLAG(IS_MAC)
  if (route_->lease && !route_->lease->IsLive()) {
    PostRefreshLocked();
    return std::nullopt;
  }
#endif
  const GURL url = route_->origin.Resolve(path);
  // An absolute path replaces the origin's path. Anything that leaves the
  // origin (or does not parse) is fail-closed: the other route is not tried.
  if (!url.is_valid() || !route_->origin.is_valid() ||
      !url::Origin::Create(url).IsSameOriginWith(route_->origin)) {
    PostRefreshLocked();
    return std::nullopt;
  }
  Request request;
  request.url = url;
  request.headers.SetHeader(net::HttpRequestHeaders::kAuthorization,
                            route_->authorization);
  if (!route_->device_id.empty()) {
    request.headers.SetHeader(kDeviceIdHeader, route_->device_id);
  }
  // CrossThreadSharedURLLoaderFactory::Clone() may run on any sequence; the
  // factory itself is never released here.
  request.factory = route_->factory->Clone();
#if BUILDFLAG(IS_MAC)
  request.lease = route_->lease;
#endif
  return request;
}

std::optional<MagicanSyncRoutes::Request> MagicanSyncRoutes::TakeRequest() {
  base::AutoLock lock(lock_);
  return TakeLocked(base::StrCat(
      {kCommandPathPrefix, settings_.sync_profile_id, kCommandPathSuffix}));
}

std::optional<MagicanSyncRoutes::Request> MagicanSyncRoutes::TakeRequestForPath(
    std::string_view path,
    std::optional<uint64_t> expected_revision) {
  if (!IsAllowedBrowserSyncPath(path) ||
      (path == "/api/magician/v2/browser-sync/join-offer" &&
       settings_.route != SyncRoute::kPipe)) {
    return std::nullopt;
  }
  base::AutoLock lock(lock_);
  if (expected_revision && *expected_revision != route_revision_) {
    return std::nullopt;
  }
  return TakeLocked(path);
}

uint64_t MagicanSyncRoutes::route_revision() const {
  base::AutoLock lock(lock_);
  return route_revision_;
}

void MagicanSyncRoutes::ReportHttpStatus(int http_status) {
  base::AutoLock lock(lock_);
  if (http_status == net::HTTP_OK) {
    status_ = Status::kOk;
  } else if (http_status == net::HTTP_UNAUTHORIZED) {
    status_ = Status::kPaused;
    // The local token may have rotated: pick up the current one.
    PostRefreshLocked();
  }
}

void MagicanSyncRoutes::ReportUnreachable() {
  base::AutoLock lock(lock_);
  status_ = Status::kUnreachable;
  PostRefreshLocked();
}

MagicanSyncRoutes::Status MagicanSyncRoutes::status() const {
  base::AutoLock lock(lock_);
  return status_;
}

std::string MagicanSyncRoutes::ServerLabel() const {
  // The pipe's origin is a loopback port of the iroh helper, which names
  // nothing the user knows.
  return settings_.route == SyncRoute::kLocal ? "the Magician on this Mac"
                                              : "your Magician server";
}

void MagicanSyncRoutes::PostRefreshLocked() {
  if (refresh_posted_) {
    return;
  }
  refresh_posted_ = true;
  // A strong reference: this may run on the sync sequence, where weak
  // pointers to a UI object must not be made. Deletion still happens on UI.
  ui_task_runner_->PostTask(
      FROM_HERE, base::BindOnce(&MagicanSyncRoutes::Refresh,
                                base::WrapRefCounted(this)));
}

std::unique_ptr<MagicanSyncRoutes::Network>
MagicanSyncRoutes::CreateNetwork() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(ui_sequence_checker_);
  auto network = std::make_unique<Network>();
  // Private, cache-less and direct, as Edge's pipe network: the hub is a
  // loopback origin, and no proxy, cookie or cache may sit in between.
  auto params = network::mojom::NetworkContextParams::New();
  params->http_cache_enabled = false;
  params->enable_referrers = false;
  params->initial_proxy_config = net::ProxyConfigWithAnnotation::CreateDirect();
  params->cert_verifier_params = content::GetCertVerifierParams(
      cert_verifier::mojom::CertVerifierCreationParams::New());
  content::GetNetworkService()->CreateNetworkContext(
      network->context.BindNewPipeAndPassReceiver(), std::move(params));

  mojo::PendingRemote<network::mojom::URLLoaderFactory> factory;
  auto factory_params = network::mojom::URLLoaderFactoryParams::New();
  factory_params->process_id = network::OriginatingProcessId::browser();
  network->context->CreateURLLoaderFactory(
      factory.InitWithNewPipeAndPassReceiver(), std::move(factory_params));
  network->cross_thread_factory = network::SharedURLLoaderFactory::Create(
      std::make_unique<network::CrossThreadPendingSharedURLLoaderFactory>(
          base::MakeRefCounted<network::WrapperSharedURLLoaderFactory>(
              std::move(factory))));
  return network;
}

void MagicanSyncRoutes::RetireNetwork(std::unique_ptr<Network> network) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(ui_sequence_checker_);
  if (!network->context.is_connected()) {
    return;
  }
  // Close every pooled connection to the old route, keeping the network (and
  // the lease's port reservation) until the network service has done so.
  network::mojom::NetworkContext* context = network->context.get();
  context->CloseAllConnections(base::BindOnce(
      [](std::unique_ptr<Network>) {}, std::move(network)));
}

}  // namespace magican::sync
