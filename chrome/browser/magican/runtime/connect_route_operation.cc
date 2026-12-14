// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/connect_route_operation.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "net/base/load_flags.h"
#include "net/base/net_errors.h"
#include "net/http/http_request_headers.h"
#include "net/http/http_response_headers.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "net/url_request/redirect_info.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/fetch_api.mojom-shared.h"
#include "services/network/public/mojom/url_response_head.mojom.h"

namespace magican::runtime {
namespace {

constexpr char kUnconfirmed[] =
    "Cloudflare did not confirm the device route. The saved selection was not "
    "changed. Check the tunnel and refresh before retrying.";
constexpr size_t kMaxCloudflareResponse = 1024 * 1024;
constexpr net::NetworkTrafficAnnotationTag kConnectHealthTraffic =
    net::DefineNetworkTrafficAnnotation("magican_connect_route_health", R"(
      semantics {
        sender: "Magican remote device Settings"
        description: "Checks candidate Magician backends before displaying or "
                     "changing the public device route."
        trigger: "The user opens, refreshes, or applies the route in This Mac."
        data: "A GET to /health with no cookies or credentials."
        destination: OTHER
        destination_other: "Local Magician services or the configured remote engine."
        internal { contacts { owners: "//chrome/browser/magican/runtime/BUILD.gn" } }
        user_data { type: NONE }
        last_reviewed: "2026-12-07"
      }
      policy {
        cookies_allowed: NO
        setting: "Only sent from the browser's remote device route Settings."
        policy_exception_justification: "A user-initiated health check."
      })");

constexpr net::NetworkTrafficAnnotationTag kConnectTunnelTraffic =
    net::DefineNetworkTrafficAnnotation("magican_connect_route_tunnel", R"(
      semantics {
        sender: "Magican remote device Settings"
        description: "Reads, updates and verifies the Cloudflare Tunnel ingress "
                     "for the user's public Magician device hostname."
        trigger: "The user applies a route in This Mac on a token-managed tunnel."
        data: "Cloudflare account and tunnel identifiers, the user's tunnel API "
              "token, and the existing ingress configuration and chosen origin."
        destination: OTHER
        destination_other: "api.cloudflare.com"
        internal { contacts { owners: "//chrome/browser/magican/runtime/BUILD.gn" } }
        user_data { type: ACCESS_TOKEN }
        last_reviewed: "2026-12-07"
      }
      policy {
        cookies_allowed: NO
        setting: "Requires a user-initiated switch in browser-owned runtime Settings."
        policy_exception_justification: "The user manages their own tunnel."
      })");

std::unique_ptr<network::ResourceRequest> NewRequest(const GURL& url,
                                                     std::string method) {
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = url;
  request->method = std::move(method);
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->load_flags = net::LOAD_DISABLE_CACHE;
  request->redirect_mode = network::mojom::RedirectMode::kError;
  return request;
}

std::string OriginText(const GURL& origin) {
  return origin.spec().substr(0, origin.spec().size() - 1);
}

}  // namespace

ConnectRouteOperation::ConnectRouteOperation(
    scoped_refptr<network::SharedURLLoaderFactory> factory,
    scoped_refptr<base::SequencedTaskRunner> file_runner,
    std::optional<ConnectRouteSelection> selection,
    Done done)
    : factory_(std::move(factory)),
      file_runner_(std::move(file_runner)),
      selection_(std::move(selection)),
      done_(std::move(done)) {}

ConnectRouteOperation::~ConnectRouteOperation() = default;

void ConnectRouteOperation::Start() {
  if (!factory_ || !file_runner_->PostTaskAndReplyWithResult(
                       FROM_HERE,
                       base::BindOnce(&ReadConnectRouteSettings, selection_),
                       base::BindOnce(&ConnectRouteOperation::OnSettings,
                                      weak_factory_.GetWeakPtr()))) {
    Finish(base::unexpected("The route settings are unavailable."));
  }
}

void ConnectRouteOperation::OnSettings(
    base::expected<ConnectRouteSettings, std::string> settings) {
  if (!settings) {
    Finish(base::unexpected(std::move(settings.error())));
    return;
  }
  settings_ = std::move(*settings);
  if (selection_) {
    Probe(settings_->target_origin,
          base::BindOnce(&ConnectRouteOperation::OnTargetHealth,
                         weak_factory_.GetWeakPtr()));
  } else {
    ReadHealth(0);
  }
}

void ConnectRouteOperation::ReadHealth(size_t position) {
  const std::array<GURL, 3> origins = {
      ConnectLoopbackOrigin(settings_->local_port),
      ConnectLoopbackOrigin(settings_->container_port), settings_->remote_origin};
  if (position == origins.size()) {
    Finish(base::DictValue()
               .Set("hostname", settings_->host)
               .Set("public_origin", base::StrCat({"https://", settings_->host}))
               .Set("selected_backend", settings_->selected_backend)
               .Set("local_url", OriginText(origins[0]))
               .Set("local_health", health_[0])
               .Set("container_url", OriginText(origins[1]))
               .Set("container_health", health_[1])
               .Set("remote_url", origins[2].is_valid()
                                      ? base::Value(OriginText(origins[2]))
                                      : base::Value())
               .Set("remote_health", health_[2])
               .Set("management_available", settings_->api_endpoint.is_valid())
               .Set("management_message", settings_->management_message));
    return;
  }
  if (!origins[position].is_valid()) {
    OnReadHealth(position, "unconfigured");
    return;
  }
  Probe(origins[position], base::BindOnce(&ConnectRouteOperation::OnReadHealth,
                                          weak_factory_.GetWeakPtr(), position));
}

void ConnectRouteOperation::OnReadHealth(size_t position, std::string label) {
  health_[position] = std::move(label);
  ReadHealth(position + 1);
}

void ConnectRouteOperation::OnTargetHealth(std::string label) {
  if (label != "healthy") {
    Finish(base::unexpected(base::StrCat(
        {"The selected backend did not pass /health (", label,
         "). The public route was not changed."})));
    return;
  }
  SendCloudflare(CloudflareStep::kRead);
}

void ConnectRouteOperation::Probe(const GURL& origin, HealthReply reply) {
  health_reply_ = std::move(reply);
  loader_ = network::SimpleURLLoader::Create(
      NewRequest(origin.Resolve("/health"), "GET"), kConnectHealthTraffic);
  loader_->SetTimeoutDuration(base::Seconds(5));
  loader_->SetAllowHttpErrorResults(true);
  loader_->SetOnRedirectCallback(base::BindRepeating(
      &ConnectRouteOperation::OnProbeRedirect, weak_factory_.GetWeakPtr()));
  loader_->DownloadHeadersOnly(
      factory_.get(), base::BindOnce(&ConnectRouteOperation::OnProbeHeaders,
                                     weak_factory_.GetWeakPtr()));
}

void ConnectRouteOperation::OnProbeRedirect(
    const GURL& from,
    const net::RedirectInfo& redirect,
    const network::mojom::URLResponseHead& response,
    std::vector<std::string>* removed_headers) {
  loader_.reset();
  auto reply = std::move(health_reply_);
  std::move(reply).Run(
      base::StrCat({"HTTP ", base::NumberToString(redirect.status_code)}));
}

void ConnectRouteOperation::OnProbeHeaders(
    scoped_refptr<net::HttpResponseHeaders> headers) {
  const int status = headers ? headers->response_code() : 0;
  const auto error = loader_->NetError();
  loader_.reset();
  auto reply = std::move(health_reply_);
  if (status >= 200 && status < 300 && error == net::OK) {
    std::move(reply).Run("healthy");
  } else if (status > 0) {
    std::move(reply).Run(base::StrCat({"HTTP ", base::NumberToString(status)}));
  } else {
    std::move(reply).Run(error == net::ERR_TIMED_OUT ? "timeout" : "unavailable");
  }
}

void ConnectRouteOperation::SendCloudflare(CloudflareStep step,
                                           std::string upload) {
  auto request = NewRequest(settings_->api_endpoint,
                            step == CloudflareStep::kWrite ? "PUT" : "GET");
  request->headers.SetHeader(net::HttpRequestHeaders::kAuthorization,
                             settings_->authorization);
  loader_ = network::SimpleURLLoader::Create(std::move(request),
                                             kConnectTunnelTraffic);
  loader_->SetTimeoutDuration(base::Seconds(30));
  loader_->SetOnRedirectCallback(base::BindRepeating(
      &ConnectRouteOperation::OnCloudflareRedirect,
      weak_factory_.GetWeakPtr(), step));
  if (step == CloudflareStep::kWrite) {
    loader_->AttachStringForUpload(std::move(upload), "application/json");
  }
  loader_->SetAllowHttpErrorResults(true);
  loader_->DownloadToString(
      factory_.get(), base::BindOnce(&ConnectRouteOperation::OnCloudflare,
                                     weak_factory_.GetWeakPtr(), step),
      kMaxCloudflareResponse);
}

void ConnectRouteOperation::OnCloudflareRedirect(
    CloudflareStep step,
    const GURL& from,
    const net::RedirectInfo& redirect,
    const network::mojom::URLResponseHead& response,
    std::vector<std::string>* removed_headers) {
  // Stop the loader before it can send the bearer to any redirect target.
  OnCloudflare(step, std::nullopt);
}

void ConnectRouteOperation::OnCloudflare(CloudflareStep step,
                                         std::optional<std::string> body) {
  const auto* head = loader_->ResponseInfo();
  const int status = head && head->headers ? head->headers->response_code() : 0;
  loader_.reset();
  // A reply can be lost after a successful PUT. Read back the tunnel in
  // either case and save only when it confirms the exact requested route.
  if (step == CloudflareStep::kWrite) {
    SendCloudflare(CloudflareStep::kVerify);
    return;
  }
  auto reply = body && status >= 200 && status < 300
                   ? base::JSONReader::ReadDict(*body, base::JSON_PARSE_RFC)
                   : std::nullopt;
  const bool success = reply && reply->FindBool("success").value_or(false);
  auto* config = success ? reply->FindDictByDottedPath("result.config") : nullptr;
  auto* ingress = config ? config->FindList("ingress") : nullptr;
  const bool rewrite = step == CloudflareStep::kRead;
  if (!ingress ||
      !ConfigureConnectIngress(*ingress, settings_->host,
                               settings_->target_service, rewrite,
                               require_google_callback_)) {
    Finish(base::unexpected(rewrite
        ? "Cloudflare ingress is unavailable or the managed health, API and "
          "browser host routes are missing or shadowed. The public route was "
          "not changed."
        : kUnconfirmed));
    return;
  }
  if (rewrite) {
    require_google_callback_ = HasConnectGoogleCallback(*ingress, settings_->host);
    auto update =
        base::WriteJson(base::DictValue().Set("config", std::move(*config)));
    if (!update) {
      Finish(base::unexpected("Could not prepare the tunnel change."));
      return;
    }
    SendCloudflare(CloudflareStep::kWrite, std::move(*update));
    return;
  }
  if (!file_runner_->PostTaskAndReplyWithResult(
          FROM_HERE, std::move(settings_->commit),
          base::BindOnce(&ConnectRouteOperation::OnCommit,
                         weak_factory_.GetWeakPtr()))) {
    Finish(base::unexpected(
        "The public route changed, but the local selection could not be saved."));
  }
}

void ConnectRouteOperation::OnCommit(base::expected<void, std::string> result) {
  if (!result) {
    Finish(base::unexpected(std::move(result.error())));
    return;
  }
  settings_->selected_backend = selection_->backend;
  ReadHealth(0);
}

void ConnectRouteOperation::Finish(Result result) {
  // The lifecycle service may destroy this operation from the callback.
  auto done = std::move(done_);
  std::move(done).Run(std::move(result));
}

}  // namespace magican::runtime
