// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/setup_health_wait.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "chrome/browser/magican/runtime/setup_plan.h"
#include "net/base/load_flags.h"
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

// The client timeout and the pause between tries (setup.rs:1266-1299).
constexpr base::TimeDelta kAttemptTimeout = base::Seconds(3);
constexpr base::TimeDelta kRetryDelay = base::Seconds(2);

constexpr net::NetworkTrafficAnnotationTag kSetupHealthTrafficAnnotation =
    net::DefineNetworkTrafficAnnotation("magican_runtime_setup_health", R"(
        semantics {
          sender: "Magican runtime setup"
          description:
            "While the user sets up Magican, checks that the selected "
            "Magician engine answers on /health, as the Magican desktop "
            "app's setup does: a local engine before it is selected, a "
            "remote engine's origin before it is saved, and a newly "
            "installed native backend and Magicutor before setup reports "
            "them ready."
          trigger:
            "The user continues or approves setup on the Magican setup page."
          data: "None. A GET without cookies or credentials."
          destination: OTHER
          destination_other:
            "The Magician engine origin the user entered, or the user's "
            "own services on this computer."
          internal {
            contacts {
              owners: "//chrome/browser/magican/runtime/BUILD.gn"
            }
          }
          user_data {
            type: NONE
          }
          last_reviewed: "2026-12-02"
        }
        policy {
          cookies_allowed: NO
          setting:
            "Only sent while the user runs setup on the Magican setup page."
          policy_exception_justification:
            "A reachability check of a server the user selected."
        })");

}  // namespace

SetupHealthWait::SetupHealthWait(
    scoped_refptr<network::SharedURLLoaderFactory> factory,
    GURL url,
    base::TimeDelta timeout,
    Mode mode,
    Done done)
    : factory_(std::move(factory)),
      url_(std::move(url)),
      timeout_(timeout),
      mode_(mode),
      done_(std::move(done)) {}

SetupHealthWait::~SetupHealthWait() = default;

void SetupHealthWait::Start() {
  deadline_ = base::TimeTicks::Now() + timeout_;
  if (!factory_ || !url_.is_valid() || !url_.SchemeIsHTTPOrHTTPS()) {
    base::expected<bool, std::string> invalid = base::unexpected(
        mode_ == Mode::kRemote ? "The remote backend health URL is invalid"
                               : "Failed to create HTTP client");
    // Answer later, as every other end of the wait does.
    retry_timer_.Start(
        FROM_HERE, base::TimeDelta(),
        base::BindOnce(&SetupHealthWait::Finish, base::Unretained(this),
                       std::move(invalid)));
    return;
  }
  Attempt();
}

void SetupHealthWait::Attempt() {
  if (base::TimeTicks::Now() > deadline_) {
    const std::string seconds = base::NumberToString(timeout_.InSeconds());
    if (mode_ == Mode::kRemote) {
      Finish(base::unexpected(
          last_status_ ? base::StrCat({"Remote health check returned HTTP ",
                                       base::NumberToString(*last_status_)})
                       : base::StrCat({"Remote health check timed out after ",
                                       seconds, "s"})));
    } else {
      Finish(base::unexpected(
          base::StrCat({"Health check timed out after ", seconds, "s"})));
    }
    return;
  }
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = url_;
  request->method = "GET";
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->load_flags = net::LOAD_DISABLE_CACHE;
  loader_ = network::SimpleURLLoader::Create(std::move(request),
                                             kSetupHealthTrafficAnnotation);
  loader_->SetTimeoutDuration(kAttemptTimeout);
  // A non-2xx answer is a retry, not a transport failure.
  loader_->SetAllowHttpErrorResults(true);
  // reqwest's Policy::none(): a redirect is the answer, never followed.
  loader_->SetOnRedirectCallback(base::BindRepeating(
      &SetupHealthWait::OnRedirect, weak_factory_.GetWeakPtr()));
  loader_->DownloadHeadersOnly(
      factory_.get(),
      base::BindOnce(&SetupHealthWait::OnHeaders, weak_factory_.GetWeakPtr()));
}

void SetupHealthWait::OnRedirect(
    const GURL& url_before_redirect,
    const net::RedirectInfo& redirect_info,
    const network::mojom::URLResponseHead& response_head,
    std::vector<std::string>* removed_headers) {
  // Deleting the loader here is allowed, and stops the redirect.
  loader_.reset();
  if (mode_ == Mode::kRemote) {
    std::optional<std::string> location;
    if (response_head.headers) {
      location = response_head.headers->GetNormalizedHeader("Location");
    }
    if (IsCloudflareAccessLocation(redirect_info.status_code, location)) {
      Finish(true);
      return;
    }
    last_status_ = redirect_info.status_code;
  }
  RetryLater();
}

void SetupHealthWait::OnHeaders(
    scoped_refptr<net::HttpResponseHeaders> headers) {
  loader_.reset();
  const int status = headers ? headers->response_code() : 0;
  if (status >= 200 && status < 300) {
    Finish(false);
    return;
  }
  if (status > 0 && mode_ == Mode::kRemote) {
    last_status_ = status;
  }
  RetryLater();
}

void SetupHealthWait::RetryLater() {
  retry_timer_.Start(
      FROM_HERE, kRetryDelay,
      base::BindOnce(&SetupHealthWait::Attempt, base::Unretained(this)));
}

void SetupHealthWait::Finish(base::expected<bool, std::string> result) {
  weak_factory_.InvalidateWeakPtrs();
  loader_.reset();
  retry_timer_.Stop();
  // `this` may be deleted by `done_`.
  std::move(done_).Run(std::move(result));
}

}  // namespace magican::runtime
