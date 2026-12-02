// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "chrome/browser/magican/edge/edge_browser.h"
#include "chrome/browser/magican/edge/edge_service.h"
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
constexpr size_t kMaxReachReply = 24 * 1024;
constexpr net::NetworkTrafficAnnotationTag kPipeSetupTraffic =
    net::DefineNetworkTrafficAnnotation("magican_edge_pipe_setup", R"(
      semantics {
        sender: "Magican Edge"
        description: "Reads reach and binds this device's public key."
        trigger: "The user selects peer-to-peer in native Edge Settings."
        data: "Paired-device credential and a public iroh key."
        destination: OTHER
        destination_other: "The paired HTTPS Magician server."
      }
      policy {
        cookies_allowed: NO
        setting: "User selects peer-to-peer in native Edge Settings."
        policy_exception_justification: "User-managed private server."
      })");

std::unique_ptr<network::SimpleURLLoader> MakeSetupRequest(
    const EdgePairingKey& pairing,
    std::string_view path,
    std::string_view method,
    const std::vector<std::pair<std::string, std::string>>& outer_headers) {
  auto request = std::make_unique<network::ResourceRequest>();
  GURL::Replacements url;
  url.SetPathStr(path);
  request->url = pairing.origin.ReplaceComponents(url);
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
  loader->SetTimeoutDuration(kSetupTimeout);
  return loader;
}

}  // namespace

EdgePairingKey EdgeService::PairingKey() const {
  return {configuration_->origin, profile_->workspace, profile_->device_id,
          profile_->bearer};
}

void EdgeService::RestorePipeSelection() {
  iroh_selected_ = false;
  iroh_target_.reset();
  if (!prefs_) {
    return;
  }
  const auto* saved = prefs_->GetDict(prefs::kMagicanEdgeIrohSelection)
                          .Find(configuration_->origin.spec());
  if (!saved) {
    return;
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
  if (!browser_profile_ || !iroh_selected_ || !iroh_target_ || !profile_ ||
      !configuration_ || !ownership_) {
    return;
  }
  const auto& target = *iroh_target_;
  const auto result = RefreshSelectedIrohPipe(
      *browser_profile_, EdgeReachForTarget(target),
      {target.server_id, target.peer_node_id, target.paired_local_key});
  if (!result.has_value()) {
    status_message_ = "Peer-to-peer is unavailable.";
  }
}

void EdgeService::RetirePipeSelection() {
  const bool selected = std::exchange(iroh_selected_, false);
  iroh_target_.reset();
  if (selected && browser_profile_) {
    StopSelectedIrohPipe(*browser_profile_);
  }
}

void EdgeService::SelectIrohTransport() {
  if (!browser_profile_ || !prefs_ || !configuration_ || !profile_ ||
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
      MakeSetupRequest(PairingKey(), "/api/magician/v2/devices/me", "GET",
                       profile_->outer_headers);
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
  auto request_body =
      base::WriteJson(base::DictValue().Set("peer_key", peer_key));
  if (!target || !request_body) {
    FailIrohSetup();
    return;
  }
  iroh_setup_request_ =
      MakeSetupRequest(PairingKey(), "/api/magician/v2/devices/peer-key",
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
  ScopedDictPrefUpdate(prefs_, prefs::kMagicanEdgeIrohSelection)
      ->Set(configuration_->origin.spec(), std::move(*record));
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
  if (iroh_selected_ && !CurrentPipeLease()) {
    status_message_ = "Peer-to-peer is unavailable. Retry or select HTTPS.";
  }
}

void EdgeService::SelectHttpsTransport() {
  if (!prefs_ || !configuration_ || !profile_ || !ownership_ ||
      !iroh_selected_ || credential_operation_pending_) {
    return;
  }
  ScopedDictPrefUpdate(prefs_, prefs::kMagicanEdgeIrohSelection)
      ->Remove(configuration_->origin.spec());
  reconnect_.Stop();
  ResetConnection();
  RetirePipeSelection();
  status_message_ = {};
  Connect();
}

const iroh::VerifiedPipeLease* EdgeService::CurrentPipeLease() const {
  if (!iroh_selected_ || !iroh_target_ || !profile_ || !configuration_ ||
      !configuration_->pipe_lease ||
      !LeaseMatchesEdgeTarget(*configuration_->pipe_lease, *iroh_target_)) {
    return nullptr;
  }
  return configuration_->pipe_lease.get();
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
