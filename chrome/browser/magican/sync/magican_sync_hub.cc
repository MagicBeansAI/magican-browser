// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_hub.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "build/build_config.h"
#include "chrome/browser/magican/sync/magican_sync_routes.h"
#include "content/public/browser/browser_thread.h"
#include "net/base/load_flags.h"
#include "net/base/net_errors.h"
#include "net/http/http_response_headers.h"
#include "net/http/http_util.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "net/url_request/redirect_info.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/fetch_api.mojom.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "url/gurl.h"
#include "url/origin.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/iroh/pipe_supervisor.h"  // nogncheck
#endif

namespace magican::sync {
namespace {

constexpr size_t kMaxHubBodyBytes = 64 * 1024;

constexpr net::NetworkTrafficAnnotationTag kHubTraffic =
    net::DefineNetworkTrafficAnnotation("magican_browser_sync_hub", R"(
      semantics {
        sender: "Magican profile sync"
        description: "Lists, creates, joins or leaves a Magican sync profile, verifies its paired workspace binding, or waits for a change notice, on the user's Magician hub."
        trigger: "The user opens Magican Sync, or sync is on for this profile."
        data: "A sync profile id, a profile label the user typed, and the bearer for the local hub or the device pipe. The sync passphrase is never sent."
        destination: OTHER
        destination_other: "The user's Magician hub, on loopback or over the verified device pipe."
      }
      policy {
        cookies_allowed: NO
        setting: "Turned on per profile in Magican Sync settings."
        policy_exception_justification: "Local Magician integration that the user set up."
      })");

class HubCall : public base::RefCounted<HubCall> {
 public:
  HubCall(scoped_refptr<MagicanSyncRoutes> routes,
          MagicanSyncRoutes::Request request,
          std::string method,
          std::string body,
          base::TimeDelta timeout,
          base::OnceCallback<void(HubResponse)> done,
          bool update_route_status)
      : routes_(std::move(routes)),
        request_(std::move(request)),
        method_(std::move(method)),
        body_(std::move(body)),
        timeout_(timeout),
        done_(std::move(done)),
        update_route_status_(update_route_status) {}

  HubCall(const HubCall&) = delete;
  HubCall& operator=(const HubCall&) = delete;

  void Start() {
    DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
    auto resource = std::make_unique<network::ResourceRequest>();
    resource->url = request_.url;
    resource->method = method_;
    resource->credentials_mode = network::mojom::CredentialsMode::kOmit;
    resource->load_flags = net::LOAD_DISABLE_CACHE;
    resource->headers = request_.headers;
    factory_ =
        network::SharedURLLoaderFactory::Create(std::move(request_.factory));
    loader_ =
        network::SimpleURLLoader::Create(std::move(resource), kHubTraffic);
    loader_->SetAllowHttpErrorResults(true);
    loader_->SetTimeoutDuration(timeout_);
    // Any redirect would carry the bearer off the origin. Drop the load.
    loader_->SetOnRedirectCallback(
        base::BindRepeating(&HubCall::OnRedirect, base::Unretained(this)));
    if (!body_.empty()) {
      loader_->AttachStringForUpload(body_, "application/json");
    }
    loader_->DownloadToString(
        factory_.get(),
        base::BindOnce(&HubCall::OnComplete, base::RetainedRef(this)),
        kMaxHubBodyBytes);
  }

  void Cancel() {
    DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
    if (finished_) {
      return;
    }
    finished_ = true;
    loader_.reset();
    done_.Reset();
  }

 private:
  friend class base::RefCounted<HubCall>;
  ~HubCall() { loader_.reset(); }

  void OnRedirect(const GURL& /*url_before_redirect*/,
                  const net::RedirectInfo& /*redirect_info*/,
                  const network::mojom::URLResponseHead& /*response_head*/,
                  std::vector<std::string>* /*removed_headers*/) {
    HubResponse response;
    response.rejected = true;
    response.net_error = net::ERR_ABORTED;
    Finish(std::move(response));
  }

  void OnComplete(std::optional<std::string> body) {
    DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
    if (finished_ || !loader_) {
      return;
    }
    HubResponse response;
    response.net_error = loader_->NetError();
    const network::mojom::URLResponseHead* info = loader_->ResponseInfo();
    if (info && info->headers) {
      response.http_status = info->headers->response_code();
    }
    const GURL& final_url = loader_->GetFinalURL();
#if BUILDFLAG(IS_MAC)
    const bool lease_dead = request_.lease && !request_.lease->IsLive();
#else
    const bool lease_dead = false;
#endif
    const bool off_origin =
        !final_url.is_valid() || !request_.url.is_valid() ||
        !url::Origin::Create(final_url).IsSameOriginWith(request_.url);
    if (lease_dead || off_origin) {
      // The body is not from the hub this request was allowed to use.
      response.rejected = true;
      response.json.reset();
      if (update_route_status_) {
        routes_->ReportUnreachable();
      }
      Finish(std::move(response));
      return;
    }
    if (info && info->headers) {
      if (auto retry_after =
              info->headers->GetNormalizedHeader("Retry-After")) {
        net::HttpUtil::ParseRetryAfterHeader(*retry_after, base::Time::Now(),
                                             &response.retry_after);
      }
    }
    if (response.net_error != net::OK) {
      if (update_route_status_) {
        routes_->ReportUnreachable();
      }
      Finish(std::move(response));
      return;
    }
    if (update_route_status_) {
      routes_->ReportHttpStatus(response.http_status);
    }
    if (body && (response.http_status == 200 || response.http_status == 201)) {
      std::optional<base::Value> parsed =
          base::JSONReader::Read(*body, base::JSON_PARSE_RFC);
      if (parsed && parsed->is_dict()) {
        response.json = std::move(parsed->GetDict());
      }
    }
    Finish(std::move(response));
  }

  void Finish(HubResponse response) {
    if (finished_) {
      return;
    }
    finished_ = true;
    // `done` may drop the last external ref. The loader may also be deleted
    // here, from its own redirect callback, which it allows; this ref keeps
    // the call alive until that callback has returned.
    scoped_refptr<HubCall> keep_alive(this);
    loader_.reset();
    if (done_) {
      std::move(done_).Run(std::move(response));
    }
  }

  const scoped_refptr<MagicanSyncRoutes> routes_;
  MagicanSyncRoutes::Request request_;
  const std::string method_;
  const std::string body_;
  const base::TimeDelta timeout_;
  base::OnceCallback<void(HubResponse)> done_;
  const bool update_route_status_;
  scoped_refptr<network::SharedURLLoaderFactory> factory_;
  std::unique_ptr<network::SimpleURLLoader> loader_;
  bool finished_ = false;
};

class HubRequestHandle : public HubRequest {
 public:
  explicit HubRequestHandle(scoped_refptr<HubCall> call)
      : call_(std::move(call)) {}
  ~HubRequestHandle() override { Cancel(); }

  void Cancel() override {
    if (call_) {
      call_->Cancel();
      call_.reset();
    }
  }

 private:
  scoped_refptr<HubCall> call_;
};

}  // namespace

std::unique_ptr<HubRequest> StartHubRequest(
    scoped_refptr<MagicanSyncRoutes> routes,
    std::string_view method,
    std::string path,
    std::string body,
    base::TimeDelta timeout,
    base::OnceCallback<void(HubResponse)> done,
    bool update_route_status,
    std::optional<uint64_t> expected_route_revision) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  DCHECK(routes);
  std::optional<MagicanSyncRoutes::Request> request =
      routes->TakeRequestForPath(path, expected_route_revision);
  if (!request || !request->factory) {
    // The callback owns the caller's reply. Run it here so a missing route
    // still answers, and does not try the other route.
    HubResponse response;
    response.rejected = true;
    response.net_error = net::ERR_CONNECTION_REFUSED;
    std::move(done).Run(std::move(response));
    return nullptr;
  }
  auto call = base::MakeRefCounted<HubCall>(
      std::move(routes), std::move(*request), std::string(method),
      std::move(body), timeout, std::move(done), update_route_status);
  call->Start();
  return std::make_unique<HubRequestHandle>(std::move(call));
}

}  // namespace magican::sync
