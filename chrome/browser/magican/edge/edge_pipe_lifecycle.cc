// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/edge/edge_browser.h"
#include "chrome/browser/magican/edge/edge_service.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "net/base/load_flags.h"
#include "net/base/net_errors.h"
#include "net/http/http_response_headers.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/fetch_api.mojom-shared.h"
#include "services/network/public/mojom/url_response_head.mojom.h"

namespace magican::edge {
namespace {

constexpr auto kSetupTimeout = base::Seconds(15);
constexpr auto kReachTimeout = base::Seconds(5);
constexpr auto kRouteRefresh = base::Seconds(10);
constexpr auto kRouteExpiry = base::Seconds(25);
constexpr auto kMaxReopenBackoff = base::Seconds(60);
constexpr std::string_view kPairedReachPath = "/api/magician/v2/devices/me";
constexpr size_t kMaxReachReply = 24 * 1024;
constexpr net::NetworkTrafficAnnotationTag kPipeSetupTraffic =
    net::DefineNetworkTrafficAnnotation("magican_edge_pipe_setup", R"(
      semantics {
        sender: "Magican Edge"
        description: "Reads reach and binds this device's public key."
        trigger: "The user views available routes, selects peer-to-peer, or Edge reconnects that route."
        data: "Paired-device credential and a public iroh key."
        destination: OTHER
        destination_other: "The paired Magician server over HTTPS or the authenticated iroh pipe."
      }
      policy {
        cookies_allowed: NO
        setting: "User selects peer-to-peer in native Edge Settings."
        policy_exception_justification: "User-managed private server."
      })");

std::unique_ptr<network::SimpleURLLoader> MakeSetupRequest(
    const EdgePairingKey& pairing,
    const GURL& endpoint,
    std::string_view path,
    std::string_view method,
    const std::vector<std::pair<std::string, std::string>>& outer_headers,
    base::TimeDelta timeout = kSetupTimeout) {
  auto request = std::make_unique<network::ResourceRequest>();
  GURL::Replacements url;
  url.SetPathStr(path);
  request->url = endpoint.ReplaceComponents(url);
  request->method = std::string(method);
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->redirect_mode = network::mojom::RedirectMode::kError;
  request->load_flags = net::LOAD_DISABLE_CACHE;
  request->headers.SetHeader("Authorization",
                             base::StrCat({"Bearer ", pairing.bearer}));
  request->headers.SetHeader("X-Magician-Device-Id",
                             std::string(pairing.device_id));
  for (const auto& [name, value] : outer_headers) {
    request->headers.SetHeader(name, value);
  }
  auto loader =
      network::SimpleURLLoader::Create(std::move(request), kPipeSetupTraffic);
  loader->SetTimeoutDuration(timeout);
  return loader;
}

}  // namespace

EdgePairingKey EdgeService::PairingKey() const {
  return {configuration_->origin, profile_->workspace, profile_->device_id,
          profile_->bearer};
}

std::optional<std::string> EdgeService::WorkspacePipeSelectionKey() const {
  if (!configuration_ || !profile_)
    return std::nullopt;
  const auto origin = credential::ParseApiOrigin(configuration_->origin.spec());
  if (!origin)
    return std::nullopt;
  auto key = credential::EdgeWorkspaceKeychainAccount(
      *origin, profile_->principal, profile_->workspace);
  return key.empty() ? std::nullopt : std::make_optional(std::move(key));
}

void EdgeService::ClearRouteAdvertisement() {
  route_advertisement_request_.reset();
  route_advertisement_.reset();
  route_server_id_.clear();
  next_route_refresh_ = {};
  route_advertisement_expiry_ = {};
}

void EdgeService::RefreshRouteAdvertisement() {
  const auto now = base::TimeTicks::Now();
  if (!configuration_ || !profile_ || !ownership_ ||
      route_advertisement_request_ || now < next_route_refresh_) {
    return;
  }
  next_route_refresh_ = now + kRouteRefresh;
  route_advertisement_request_ =
      MakeSetupRequest(PairingKey(), configuration_->origin, kPairedReachPath,
                       "GET", profile_->outer_headers, kReachTimeout);
  route_advertisement_request_->DownloadToString(
      host_factory_.get(),
      base::BindOnce(&EdgeService::OnRouteAdvertisement,
                     weak_factory_.GetWeakPtr(), settings_revision_),
      kMaxReachReply);
}

void EdgeService::OnRouteAdvertisement(uint64_t revision,
                                       std::optional<std::string> response) {
  if (revision != settings_revision_ || !route_advertisement_request_) {
    return;
  }
  const bool read =
      route_advertisement_request_->NetError() == net::OK && response;
  route_advertisement_request_.reset();
  if (read && configuration_ && profile_ && ownership_) {
    NoteRouteAdvertisement(*response);
  } else {
    route_advertisement_.reset();
  }
}

void EdgeService::NoteRouteAdvertisement(const std::string& response) {
  const std::string_view server_pin =
      iroh_target_ ? iroh_target_->server_id : route_server_id_;
  const std::string_view node_pin =
      iroh_target_ ? std::string_view(iroh_target_->peer_node_id)
                   : std::string_view();
  auto advertisement =
      ParseEdgeRouteAdvertisement(response, PairingKey(), server_pin, node_pin);
  if (advertisement) {
    route_server_id_ = advertisement->server_id;
    route_advertisement_expiry_ = base::TimeTicks::Now() + kRouteExpiry;
  }
  route_advertisement_ = std::move(advertisement);
}

void EdgeService::RestorePipeSelection() {
  iroh_selected_ = false;
  iroh_target_.reset();
  // A stored peer preference means nothing where the route cannot open: stay
  // on HTTPS and leave the stored value alone.
  if (!prefs_ || !kPeerRouteSupportedLocally) {
    return;
  }
  const auto& selections = prefs_->GetDict(prefs::kMagicanEdgeIrohSelection);
  const auto scoped_key = WorkspacePipeSelectionKey();
  const auto* saved = scoped_key ? selections.Find(*scoped_key) : nullptr;
  if (!saved) {
    // Read a legacy origin selection only when its authenticated binding is
    // for this exact Workspace and device.
    const auto* legacy = selections.FindDict(configuration_->origin.spec());
    if (!legacy || !OpenEdgePipeTarget(*legacy, PairingKey()))
      return;
    saved = selections.Find(configuration_->origin.spec());
  }
  iroh_selected_ = true;
  if (const auto* dict = saved->GetIfDict()) {
    iroh_target_ = OpenEdgePipeTarget(*dict, PairingKey());
  }
  if (!iroh_target_) {
    status_message_ =
        "Peer-to-peer pairing changed. Select HTTPS to reconnect.";
    return;
  }
  OpenSelectedPipe();
}

void EdgeService::OpenSelectedPipe() {
  if (!pipe_opener_ || !iroh_selected_ || !iroh_target_ || !profile_ ||
      !configuration_ || !ownership_ || iroh_pin_changed_ ||
      https_reach_request_ || pipe_open_pending_ || CurrentPipeLease()) {
    return;
  }
  pipe_retry_.Stop();
  status_message_ = "Checking peer-to-peer reach.";
  https_reach_request_ =
      MakeSetupRequest(PairingKey(), configuration_->origin, kPairedReachPath,
                       "GET", profile_->outer_headers, kReachTimeout);
  https_reach_request_->DownloadToString(
      host_factory_.get(),
      base::BindOnce(&EdgeService::OnHttpsReach, weak_factory_.GetWeakPtr(),
                     settings_revision_),
      kMaxReachReply);
}

void EdgeService::OnHttpsReach(uint64_t revision,
                               std::optional<std::string> response) {
  if (revision != settings_revision_ || !https_reach_request_) {
    return;
  }
  const bool ok = https_reach_request_->NetError() == net::OK && response;
  https_reach_request_.reset();
  if (!iroh_target_ || CurrentPipeLease()) {
    return;
  }
  refresh_reach_over_pipe_ = !ok || !ApplyReachRefresh(*response);
  if (iroh_pin_changed_) {
    return;
  }
  const auto& target = *iroh_target_;
  pipe_open_pending_ = true;
  status_message_ = "Connecting peer-to-peer.";
  const auto result = pipe_opener_.Run(
      EdgeReachForTarget(target),
      {target.server_id, target.peer_node_id, target.paired_local_key});
  if (!result.has_value()) {
    ReportIrohRouteUnavailable();
  }
}

void EdgeService::RefreshReachOverPipe(
    network::mojom::URLLoaderFactory* factory) {
  const auto* lease = CurrentPipeLease();
  if (!lease || pipe_reach_request_) {
    return;
  }
  pipe_reach_request_ =
      MakeSetupRequest(PairingKey(), lease->effective_origin(),
                       kPairedReachPath, "GET", {}, kReachTimeout);
  pipe_reach_request_->DownloadToString(
      factory,
      base::BindOnce(&EdgeService::OnPipeReach, weak_factory_.GetWeakPtr(),
                     settings_revision_, lease->generation()),
      kMaxReachReply);
}

void EdgeService::OnPipeReach(uint64_t revision,
                              uint64_t generation,
                              std::optional<std::string> response) {
  if (revision != settings_revision_ || !pipe_reach_request_) {
    return;
  }
  const bool ok = pipe_reach_request_->NetError() == net::OK && response;
  pipe_reach_request_.reset();
  const auto* lease = CurrentPipeLease();
  if (!lease || lease->generation() != generation) {
    return;
  }
  refresh_reach_over_pipe_ = false;
  if (ok) {
    ApplyReachRefresh(*response);
  }
}

bool EdgeService::ApplyReachRefresh(const std::string& response) {
  NoteRouteAdvertisement(response);
  auto target = ParsePinnedEdgeReach(response, *iroh_target_, PairingKey());
  if (!target.has_value()) {
    if (target.error() == iroh::PipeReachError::kPairingMismatch) {
      iroh_pin_changed_ = true;
      pipe_retry_.Stop();
      if (browser_profile_) {
        StopSelectedIrohPipe(*browser_profile_);
      }
      status_message_ = "Peer-to-peer identity changed. Pair again.";
    }
    return false;
  }
  if (*target == *iroh_target_) {
    return true;
  }
  auto record = SealEdgePipeTarget(*target, PairingKey());
  if (!record) {
    return false;
  }
  const auto scoped_key = WorkspacePipeSelectionKey();
  if (!scoped_key)
    return false;
  {
    ScopedDictPrefUpdate update(prefs_, prefs::kMagicanEdgeIrohSelection);
    auto scoped = record->Clone();
    scoped.Set("principal", profile_->principal);
    scoped.Set("workspace", profile_->workspace);
    scoped.Set("device_id", profile_->device_id);
    scoped.Set("origin", configuration_->origin.spec());
    update->Set(*scoped_key, std::move(scoped));
    update->Set(configuration_->origin.spec(), std::move(*record));
  }
  iroh_target_ = std::move(*target);
  return true;
}

void EdgeService::RetirePipeSelection() {
  pipe_retry_.Stop();
  https_reach_request_.reset();
  pipe_reach_request_.reset();
  pipe_backoff_ = base::Seconds(2);
  pipe_open_pending_ = false;
  refresh_reach_over_pipe_ = false;
  iroh_pin_changed_ = false;
  const bool selected = std::exchange(iroh_selected_, false);
  iroh_target_.reset();
  if (selected && browser_profile_) {
    StopSelectedIrohPipe(*browser_profile_);
  }
}

void EdgeService::SelectIrohTransport() {
  if (!kPeerRouteSupportedLocally || !browser_profile_ || !prefs_ || !configuration_ || !profile_ ||
      !ownership_ || iroh_selected_ || credential_operation_pending_) {
    return;
  }
  credential_operation_pending_ = true;
  status_message_ = "Checking peer-to-peer setup.";
  GetIrohDeviceIdentity(
      *browser_profile_, /*provision=*/true,
      base::BindOnce(&EdgeService::OnIrohIdentity, weak_factory_.GetWeakPtr(),
                     settings_revision_));
}

void EdgeService::OnIrohIdentity(uint64_t revision,
                                 std::string peer_key,
                                 std::string /*error*/) {
  if (revision != settings_revision_ || !configuration_ || !profile_) {
    return;
  }
  if (peer_key.empty()) {
    FailIrohSetup();
    return;
  }
  iroh_setup_request_ =
      MakeSetupRequest(PairingKey(), configuration_->origin, kPairedReachPath,
                       "GET", profile_->outer_headers);
  iroh_setup_request_->DownloadToString(
      host_factory_.get(),
      base::BindOnce(&EdgeService::OnIrohDiscovery, weak_factory_.GetWeakPtr(),
                     revision, std::move(peer_key)),
      kMaxReachReply);
}

void EdgeService::OnIrohDiscovery(uint64_t revision,
                                  std::string peer_key,
                                  std::optional<std::string> response) {
  if (revision != settings_revision_ || !configuration_ || !profile_) {
    return;
  }
  const bool ok = iroh_setup_request_->NetError() == net::OK;
  iroh_setup_request_.reset();
  auto target = ok && response
                    ? ParseEdgePairedReach(*response, peer_key, PairingKey())
                    : std::nullopt;
  if (target && !route_server_id_.empty() &&
      target->server_id != route_server_id_) {
    target.reset();
  }
  if (ok && response) {
    NoteRouteAdvertisement(*response);
  }
  auto request_body =
      base::WriteJson(base::DictValue().Set("peer_key", peer_key));
  if (!target || !request_body) {
    FailIrohSetup();
    return;
  }
  iroh_setup_request_ = MakeSetupRequest(PairingKey(), configuration_->origin,
                                         "/api/magician/v2/devices/peer-key",
                                         "POST", profile_->outer_headers);
  iroh_setup_request_->AttachStringForUpload(std::move(*request_body),
                                             "application/json");
  iroh_setup_request_->DownloadToString(
      host_factory_.get(),
      base::BindOnce(&EdgeService::OnIrohBinding, weak_factory_.GetWeakPtr(),
                     revision, std::move(*target)),
      kMaxReachReply);
}

void EdgeService::OnIrohBinding(uint64_t revision,
                                iroh::PipeTarget target,
                                std::optional<std::string> /*response*/) {
  if (revision != settings_revision_ || !configuration_ || !profile_) {
    return;
  }
  const auto* head = iroh_setup_request_->ResponseInfo();
  const bool bound = iroh_setup_request_->NetError() == net::OK && head &&
                     head->headers && head->headers->response_code() == 204;
  iroh_setup_request_.reset();
  auto record = bound ? SealEdgePipeTarget(target, PairingKey()) : std::nullopt;
  if (!record) {
    FailIrohSetup();
    return;
  }
  const auto scoped_key = WorkspacePipeSelectionKey();
  if (!scoped_key) {
    FailIrohSetup();
    return;
  }
  {
    ScopedDictPrefUpdate update(prefs_, prefs::kMagicanEdgeIrohSelection);
    auto scoped = record->Clone();
    scoped.Set("principal", profile_->principal);
    scoped.Set("workspace", profile_->workspace);
    scoped.Set("device_id", profile_->device_id);
    scoped.Set("origin", configuration_->origin.spec());
    update->Set(*scoped_key, std::move(scoped));
    update->Set(configuration_->origin.spec(), std::move(*record));
  }
  credential_operation_pending_ = false;
  iroh_selected_ = true;
  iroh_target_ = std::move(target);
  status_message_ = "Connecting peer-to-peer.";
  reconnect_.Stop();
  ResetConnection();
  OpenSelectedPipe();
}

void EdgeService::FailIrohSetup() {
  credential_operation_pending_ = false;
  status_message_ = "Could not set up peer-to-peer for this pairing.";
}

void EdgeService::ReportIrohRouteUnavailable() {
  pipe_open_pending_ = false;
  if (!iroh_selected_ || !iroh_target_ || iroh_pin_changed_ ||
      CurrentPipeLease() || pipe_retry_.IsRunning()) {
    return;
  }
  status_message_ = "Peer-to-peer is unavailable. Retrying.";
  pipe_retry_.Start(FROM_HERE, pipe_backoff_, this,
                    &EdgeService::OpenSelectedPipe);
  pipe_backoff_ = std::min(kMaxReopenBackoff, pipe_backoff_ * 2);
}

void EdgeService::SelectHttpsTransport() {
  if (!prefs_ || !configuration_ || !profile_ || !ownership_ ||
      !iroh_selected_ || credential_operation_pending_) {
    return;
  }
  {
    ScopedDictPrefUpdate update(prefs_, prefs::kMagicanEdgeIrohSelection);
    if (const auto scoped_key = WorkspacePipeSelectionKey())
      update->Remove(*scoped_key);
    const auto* legacy = update->FindDict(configuration_->origin.spec());
    if (legacy && OpenEdgePipeTarget(*legacy, PairingKey()))
      update->Remove(configuration_->origin.spec());
  }
  reconnect_.Stop();
  ResetConnection();
  RetirePipeSelection();
  status_message_ = {};
  Connect();
}

const iroh::VerifiedPipeLease* EdgeService::CurrentPipeLease() const {
  if (!iroh_selected_ || !iroh_target_ || iroh_pin_changed_ || !profile_ ||
      !configuration_ || !configuration_->pipe_lease ||
      !LeaseMatchesEdgeTarget(*configuration_->pipe_lease, *iroh_target_)) {
    return nullptr;
  }
  return configuration_->pipe_lease.get();
}

EdgeSyncPipeAccess::EdgeSyncPipeAccess() = default;
EdgeSyncPipeAccess::EdgeSyncPipeAccess(const EdgeSyncPipeAccess&) = default;
EdgeSyncPipeAccess& EdgeSyncPipeAccess::operator=(const EdgeSyncPipeAccess&) =
    default;
EdgeSyncPipeAccess::~EdgeSyncPipeAccess() = default;

bool EdgeService::HasLivePairedIrohRoute() const {
  const iroh::VerifiedPipeLease* lease = CurrentPipeLease();
  return lease && lease->IsLive() && profile_ &&
         !profile_->device_id.empty() && !profile_->bearer.empty();
}

std::optional<EdgeSyncPipeAccess> EdgeService::GetSyncPipeAccess() const {
  if (!browser_profile_ || !HasLivePairedIrohRoute()) {
    return std::nullopt;
  }
  EdgeSyncPipeAccess access;
  access.lease = configuration_->pipe_lease;
  access.engine_origin = configuration_->origin;
  access.owner_profile_path = browser_profile_->GetPath();
  access.workspace = profile_->workspace;
  access.device_id = profile_->device_id;
  access.bearer = profile_->bearer;
  return access;
}

std::optional<GURL> EdgeService::EffectiveEngineBaseUrl() const {
  if (!configuration_ || !configuration_->engine_session_active) {
    return std::nullopt;
  }
  if (!iroh_selected_) {
    return configuration_->origin;
  }
  if (const auto* lease = CurrentPipeLease()) {
    return lease->effective_origin();
  }
  return std::nullopt;
}

}  // namespace magican::edge
