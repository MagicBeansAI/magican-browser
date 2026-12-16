// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/uuid.h"
#include "chrome/browser/magican/edge/edge_enrollment.h"
#include "chrome/browser/magican/edge/edge_service.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "net/base/load_flags.h"
#include "net/base/net_errors.h"
#include "net/http/http_response_headers.h"
#include "net/http/http_util.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/fetch_api.mojom-shared.h"
#include "services/network/public/mojom/url_response_head.mojom.h"

namespace magican::edge {
namespace {

constexpr auto kEnrollmentTimeout = base::Seconds(20);
constexpr size_t kMaxEnrollmentReply = 192 * 1024;
constexpr size_t kMaxRevocationReply = 32 * 1024;

constexpr net::NetworkTrafficAnnotationTag kExchangeTraffic =
    net::DefineNetworkTrafficAnnotation("magican_edge_enrollment", R"(
      semantics {
        sender: "Magican Edge"
        description: "Enrolls the browser as a device on the selected server."
        trigger: "The user confirms a one-time link in native Edge Settings."
        data: "Enrollment ticket, generated device identifier and device label."
        destination: OTHER
        destination_other: "The selected remote Magician server."
      }
      policy {
        cookies_allowed: NO
        setting: "Only available in trusted Settings after Edge handover."
        policy_exception_justification: "User-managed private server."
      })");

constexpr net::NetworkTrafficAnnotationTag kRevokeTraffic =
    net::DefineNetworkTrafficAnnotation("magican_edge_revocation", R"(
      semantics {
        sender: "Magican Edge"
        description: "Revokes the current browser's device pairing."
        trigger: "The user selects Revoke this device in native Edge Settings."
        data: "Device identifier, engine session credential and optional Access headers."
        destination: OTHER
        destination_other: "The selected remote Magician server."
      }
      policy {
        cookies_allowed: NO
        setting: "Only available for an enrolled browser Edge device."
        policy_exception_justification: "User-managed private server."
      })");

}  // namespace

EdgeService::Status EdgeService::GetStatus() const {
  const bool reach_current =
      route_advertisement_ &&
      base::TimeTicks::Now() < route_advertisement_expiry_;
  return {
      .origin = configuration_ ? configuration_->origin : GURL(),
      .owner = !!ownership_,
      .enrolled = profile_.has_value(),
      .workspace = profile_ ? profile_->workspace : std::string(),
      .device_id = profile_ ? profile_->device_id : std::string(),
      .remote_browser_control_allowed = IsRemoteBrowserControlAllowed(),
      .connected =
          session_.has_value() && (!iroh_selected_ || CurrentPipeLease()),
      .iroh_selected = iroh_selected_,
      .lan_advertised = reach_current && route_advertisement_->lan,
      .https_advertised = reach_current && route_advertisement_->https,
      .peer_advertised = reach_current && route_advertisement_->peer,
      .confirmation_pending = pending_enrollment_.has_value(),
      .working = credential_operation_pending_ || ownership_pending_ ||
                 ownership_retry_.IsRunning() || !!enrollment_exchange_,
      .message = ownership_retry_.IsRunning()
                     ? "Waiting for the browser Edge lease."
                     : status_message_,
  };
}

bool EdgeService::PrepareWorkspaceEnrollment(std::string workspace) {
  if (!configuration_ || !ownership_ || !profile_ || workspace.empty() ||
      workspace.size() > 160 || workspace == profile_->workspace ||
      pending_enrollment_ || enrollment_exchange_ || credential_operation_pending_)
    return false;
  workspace_enrollment_intent_ = WorkspaceEnrollmentIntent{
      profile_->principal, std::move(workspace), base::TimeTicks::Now() + base::Minutes(5)};
  return true;
}

bool EdgeService::HasPendingWorkspaceEnrollment() const {
  return workspace_enrollment_intent_ &&
         base::TimeTicks::Now() < workspace_enrollment_intent_->expires &&
         profile_ && profile_->principal == workspace_enrollment_intent_->principal;
}

bool EdgeService::StageEnrollment(EnrollmentTicket ticket) {
  if (!configuration_ || !ownership_ ||
      ticket.origin != configuration_->origin ||
      (profile_ && !HasPendingWorkspaceEnrollment()) ||
      (workspace_enrollment_intent_ && !HasPendingWorkspaceEnrollment()) ||
      pending_enrollment_ || enrollment_exchange_ || enrollment_to_save_ ||
      credential_operation_pending_) {
    return false;
  }
  pending_enrollment_ = std::move(ticket);
  status_message_ = "Confirm enrollment with the selected server.";
  return true;
}

GURL EdgeService::GetEnrollmentSettingsUrl() const {
  if (!configuration_ || !ownership_ || enrollment_to_save_) {
    return {};
  }
  GURL::Replacements replacements;
  replacements.SetPathStr("/settings");
  replacements.SetRefStr("devices");
  return configuration_->origin.ReplaceComponents(replacements);
}

void EdgeService::ConfirmEnrollment() {
  if (!pending_enrollment_ || !configuration_ || !ownership_ ||
      (profile_ && !HasPendingWorkspaceEnrollment()) ||
      (workspace_enrollment_intent_ && !HasPendingWorkspaceEnrollment()) ||
      credential_operation_pending_ || enrollment_exchange_) {
    return;
  }
  const GURL origin = configuration_->origin;
  auto ticket = std::move(*pending_enrollment_);
  pending_enrollment_.reset();
  if (origin != ticket.origin) {
    status_message_ = "The selected server changed. Start enrollment again.";
    return;
  }
  std::string id = base::StrCat(
      {"desktop-", base::Uuid::GenerateRandomV4().AsLowercaseString()});
  auto body = EncodeEnrollmentExchange(ticket, id, "Magican");
  if (!body) {
    status_message_ = "Could not prepare enrollment.";
    return;
  }

  GURL::Replacements replacements;
  replacements.SetPathStr("/api/magician/v2/devices/enrollment/exchange");
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = origin.ReplaceComponents(replacements);
  request->method = "POST";
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->redirect_mode = network::mojom::RedirectMode::kError;
  request->load_flags = net::LOAD_DISABLE_CACHE;
  enrollment_exchange_ =
      network::SimpleURLLoader::Create(std::move(request), kExchangeTraffic);
  enrollment_exchange_->SetTimeoutDuration(kEnrollmentTimeout);
  enrollment_exchange_->AttachStringForUpload(std::move(*body),
                                              "application/json");
  status_message_ = "Enrolling with the selected server.";
  enrollment_exchange_->DownloadToString(
      host_factory_.get(),
      base::BindOnce(&EdgeService::OnEnrollmentExchange,
                     weak_factory_.GetWeakPtr(), settings_revision_,
                     std::move(id)),
      kMaxEnrollmentReply);
}

void EdgeService::CancelEnrollment() {
  if (pending_enrollment_) {
    pending_enrollment_.reset();
    status_message_ = "Enrollment cancelled.";
  }
  if (secondary_setup_profile_) {
    ClearSecondaryPipeSetup();
    credential_operation_pending_ = false;
  }
  workspace_enrollment_intent_.reset();
}

void EdgeService::OnEnrollmentExchange(uint64_t revision,
                                       std::string device_id,
                                       std::optional<std::string> response) {
  enrollment_exchange_.reset();
  if (revision != settings_revision_ || !configuration_ || !ownership_) {
    return;
  }
  auto encoded = response ? DecodeEnrolledProfile(configuration_->origin,
                                                  device_id, *response)
                          : std::nullopt;
  auto offered = encoded ? ReadProfile(configuration_->origin, encoded) : std::nullopt;
  if (!offered || (workspace_enrollment_intent_ &&
      (!HasPendingWorkspaceEnrollment() ||
       offered->principal != workspace_enrollment_intent_->principal ||
       offered->workspace != workspace_enrollment_intent_->workspace))) {
    if (encoded)
      std::fill(encoded->begin(), encoded->end(), '\0');
    if (offered)
      std::fill(offered->bearer.begin(), offered->bearer.end(), '\0');
    workspace_enrollment_intent_.reset();
    status_message_ = "Enrollment failed. Request a new link from the selected workspace.";
    return;
  }
  std::fill(offered->bearer.begin(), offered->bearer.end(), '\0');
  StoreEnrollment(std::move(*encoded));
}

void EdgeService::StoreEnrollment(std::string encoded) {
  if (workspace_enrollment_intent_ && !HasPendingWorkspaceEnrollment()) {
    std::fill(encoded.begin(), encoded.end(), '\0');
    workspace_enrollment_intent_.reset();
    status_message_ = "The workspace pairing request expired.";
    return;
  }
  credential_operation_pending_ = true;
  std::string profile = encoded;
  auto reply = base::BindOnce(&EdgeService::OnEnrollmentStored,
                              weak_factory_.GetWeakPtr(), settings_revision_, ownership_,
                              std::move(encoded));
  if (workspace_enrollment_intent_) {
    credentials_->StoreEdgeWorkspaceProfile(configuration_->origin,
                                             std::move(profile), std::move(reply));
  } else {
    credentials_->StoreEdgeProfile(configuration_->origin,
                                   std::move(profile), std::move(reply));
  }
}

void EdgeService::OnEnrollmentStored(uint64_t revision,
                                     scoped_refptr<OwnershipLease>,
                                     std::string encoded,
                                     bool stored) {
  if (revision != settings_revision_) {
    return;
  }
  credential_operation_pending_ = false;
  if (!stored) {
    enrollment_to_save_ = std::move(encoded);
    status_message_ = "Could not save enrollment in Keychain. Select Retry.";
    return;
  }
  if (workspace_enrollment_intent_) {
    StartSecondaryPipeSetup(std::move(encoded));
    return;
  }
  OnProfile(revision, std::move(encoded));
}

void EdgeService::RetryCredentials() {
  if (!configuration_ || !ownership_ || credential_operation_pending_ ||
      enrollment_exchange_) {
    return;
  }
  if (enrollment_to_save_) {
    std::string encoded = std::move(*enrollment_to_save_);
    enrollment_to_save_.reset();
    StoreEnrollment(std::move(encoded));
    return;
  }
  if (profile_) {
    if (iroh_selected_ && !CurrentPipeLease()) {
      OpenSelectedPipe();
      return;
    }
    if (!session_ && !socket_) {
      reconnect_.Stop();
      Connect();
    }
    return;
  }
  credential_operation_pending_ = true;
  status_message_ = "Waiting for Keychain authorization.";
  credentials_->RetryEdgeProfileAuthorization(
      configuration_->origin,
      base::BindOnce(&EdgeService::OnExplicitRead, weak_factory_.GetWeakPtr(),
                     settings_revision_, ownership_));
}

void EdgeService::OnExplicitRead(uint64_t revision,
                                 scoped_refptr<OwnershipLease>,
                                 std::optional<std::string> encoded) {
  if (revision != settings_revision_) {
    return;
  }
  credential_operation_pending_ = false;
  if (encoded && configuration_ &&
      ReadProfile(configuration_->origin, encoded)) {
    pending_enrollment_.reset();
  }
  OnProfile(revision, std::move(encoded));
}

void EdgeService::RevokeEnrollment() {
  if (!configuration_ || !ownership_ || !profile_ ||
      credential_operation_pending_ || enrollment_exchange_) {
    return;
  }
  credential_operation_pending_ = true;
  status_message_ = "Revoking this device.";
  credentials_->ReadAuthorizedEngineBearer(
      configuration_->origin, base::BindOnce(&EdgeService::OnRevocationBearer,
                                             weak_factory_.GetWeakPtr(),
                                             settings_revision_, ownership_));
}

void EdgeService::OnRevocationBearer(uint64_t revision,
                                     scoped_refptr<OwnershipLease>,
                                     std::optional<std::string> bearer) {
  if (revision != settings_revision_ || !configuration_ || !profile_ ||
      !ownership_) {
    return;
  }
  if (!bearer || bearer->empty() || bearer->size() > 32768 ||
      !net::HttpUtil::IsValidHeaderValue(*bearer) ||
      profile_->device_id == "." || profile_->device_id == "..") {
    credential_operation_pending_ = false;
    status_message_ = "Authorize the selected server session before revoking.";
    return;
  }
  const std::string path =
      base::StrCat({"/api/magician/v2/devices/",
                    base::EscapeQueryParamValue(profile_->device_id, false)});
  GURL::Replacements replacements;
  replacements.SetPathStr(path);
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = configuration_->origin.ReplaceComponents(replacements);
  request->method = "DELETE";
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->redirect_mode = network::mojom::RedirectMode::kError;
  request->load_flags = net::LOAD_DISABLE_CACHE;
  request->headers.SetHeader("Authorization",
                             base::StrCat({"Bearer ", *bearer}));
  if (IsRemoteEdgeOrigin(configuration_->origin)) {
    for (const auto& [name, value] : profile_->outer_headers) {
      request->headers.SetHeader(name, value);
    }
  }
  revocation_request_ =
      network::SimpleURLLoader::Create(std::move(request), kRevokeTraffic);
  revocation_request_->SetTimeoutDuration(kEnrollmentTimeout);
  revocation_request_->DownloadToString(
      host_factory_.get(),
      base::BindOnce(&EdgeService::OnRevocationReply,
                     weak_factory_.GetWeakPtr(), revision),
      kMaxRevocationReply);
}

void EdgeService::OnRevocationReply(uint64_t revision,
                                    std::optional<std::string>) {
  const auto* response = revocation_request_->ResponseInfo();
  const int code =
      response && response->headers ? response->headers->response_code() : 0;
  const bool revoked =
      revocation_request_->NetError() == net::OK && code >= 200 && code < 300;
  revocation_request_.reset();
  if (revision != settings_revision_ || !configuration_ || !profile_ ||
      !ownership_) {
    return;
  }
  if (!revoked) {
    credential_operation_pending_ = false;
    status_message_ = "Could not revoke this device. Retry from Settings.";
    return;
  }
  std::string device = profile_->device_id;
  const auto scoped_key = WorkspacePipeSelectionKey();
  reconnect_.Stop();
  ResetConnection();
  if (prefs_) {
    ScopedDictPrefUpdate update(prefs_, prefs::kMagicanEdgeIrohSelection);
    if (scoped_key)
      update->Remove(*scoped_key);
    update->Remove(configuration_->origin.spec());
  }
  profile_.reset();
  ClearRouteAdvertisement();
  RetirePipeSelection();
  credentials_->DeleteEdgeProfile(
      configuration_->origin, std::move(device),
      base::BindOnce(&EdgeService::OnRevokedProfileRemoved,
                     weak_factory_.GetWeakPtr(), revision, ownership_));
}

void EdgeService::OnRevokedProfileRemoved(uint64_t revision,
                                          scoped_refptr<OwnershipLease>,
                                          bool removed) {
  if (revision != settings_revision_) {
    return;
  }
  credential_operation_pending_ = false;
  status_message_ =
      removed ? "Device revoked."
              : "Device revoked. The old Keychain item could not be removed.";
}

}  // namespace magican::edge
