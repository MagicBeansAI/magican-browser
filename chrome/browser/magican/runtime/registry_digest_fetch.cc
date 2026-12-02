// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/registry_digest_fetch.h"

#include <stddef.h>

#include <map>
#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/location.h"
#include "base/notreached.h"
#include "base/strings/strcat.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "net/base/load_flags.h"
#include "net/http/http_request_headers.h"
#include "net/http/http_response_headers.h"
#include "net/http/http_util.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "net/url_request/redirect_info.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/fetch_api.mojom-shared.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "url/origin.h"
#include "url/url_constants.h"

namespace magican::runtime {
namespace {

// The registry client's timeout (apple.rs:686-689), per request.
constexpr base::TimeDelta kRequestTimeout = base::Seconds(20);
constexpr size_t kMaxManifestBytes = 1024 * 1024;
constexpr size_t kMaxTokenBytes = 64 * 1024;

constexpr int kUnauthorized = 401;
constexpr int kMethodNotAllowed = 405;

constexpr net::NetworkTrafficAnnotationTag kUpdateCheckTrafficAnnotation =
    net::DefineNetworkTrafficAnnotation("magican_runtime_update_check", R"(
        semantics {
          sender: "Magican runtime lifecycle"
          description:
            "Asks the container image registry of the Magician image named "
            "in the user's magician.toml (ghcr.io by default) for that "
            "image's current digest, to tell whether a newer image exists, "
            "as the Magican desktop app's update check does. Only for "
            "Apple Container; with Docker, the docker CLI asks the registry "
            "itself."
          trigger:
            "A Magican page asks for an update check."
          data:
            "The image name and tag. When the registry asks for one, an "
            "anonymous pull token that the registry itself issued for this "
            "check. No cookies or user credentials."
          destination: OTHER
          destination_other:
            "The container image registry of the configured Magician image, "
            "and the token service it names."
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
            "Only sent when a Magican page asks for an update check."
          policy_exception_justification:
            "An update check of the user's own configured image."
        })");

bool IsSuccess(int status) {
  return status >= 200 && status < 300;
}

std::optional<base::Value> ParseJson(std::string_view json) {
  return base::JSONReader::Read(json, base::JSON_PARSE_RFC);
}

}  // namespace

struct RegistryDigestFetch::Response {
  // Zero when no response head arrived.
  int status = 0;
  std::optional<std::string> content_digest;
  std::optional<std::string> challenge;
  // Unset when the transfer failed or the body was over its cap.
  std::optional<std::string> body;
};

RegistryDigestFetch::RegistryDigestFetch(
    scoped_refptr<network::SharedURLLoaderFactory> factory,
    OciImageRef ref,
    Done done)
    : factory_(std::move(factory)),
      ref_(std::move(ref)),
      manifest_url_(RegistryManifestUrl(ref_)),
      done_(std::move(done)) {}

RegistryDigestFetch::~RegistryDigestFetch() = default;

void RegistryDigestFetch::Start() {
  if (!factory_ || !manifest_url_.is_valid()) {
    // Answer later, as every other end does.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&RegistryDigestFetch::Finish,
                                  weak_factory_.GetWeakPtr(), std::string()));
    return;
  }
  Send(Step::kHead);
}

void RegistryDigestFetch::Send(Step step) {
  step_ = step;
  auto request = std::make_unique<network::ResourceRequest>();
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->load_flags = net::LOAD_DISABLE_CACHE;
  size_t max_body = kMaxManifestBytes;
  if (step == Step::kToken) {
    // The token GET sends no headers of its own (apple.rs:850-859).
    request->url = token_url_;
    request->method = "GET";
    max_body = kMaxTokenBytes;
  } else {
    request->url = manifest_url_;
    request->method =
        step == Step::kHead || step == Step::kHeadWithToken ? "HEAD" : "GET";
    request->headers.SetHeader(net::HttpRequestHeaders::kAccept,
                               kManifestAccept);
    if (token_) {
      // Validated by RegistryTokenFromBody; checked again here, since
      // SetHeader CHECKs and a bad value must fail the check, not crash.
      std::string authorization = base::StrCat({"Bearer ", *token_});
      if (!net::HttpUtil::IsValidHeaderValue(authorization)) {
        Finish(std::string());
        return;
      }
      request->headers.SetHeader(net::HttpRequestHeaders::kAuthorization,
                                 std::move(authorization));
    }
  }
  loader_ = network::SimpleURLLoader::Create(std::move(request),
                                             kUpdateCheckTrafficAnnotation);
  loader_->SetTimeoutDuration(kRequestTimeout);
  // A 401 or 405 is an answer to act on, not a transport failure.
  loader_->SetAllowHttpErrorResults(true);
  loader_->SetOnRedirectCallback(base::BindRepeating(
      &RegistryDigestFetch::OnRedirect, weak_factory_.GetWeakPtr()));
  loader_->DownloadToString(
      factory_.get(),
      base::BindOnce(&RegistryDigestFetch::OnBody, weak_factory_.GetWeakPtr()),
      max_body);
}

void RegistryDigestFetch::OnRedirect(
    const GURL& url_before_redirect,
    const net::RedirectInfo& redirect_info,
    const network::mojom::URLResponseHead& response_head,
    std::vector<std::string>* removed_headers) {
  const bool carries_token = step_ != Step::kToken && token_.has_value();
  if (redirect_info.new_url.SchemeIs(url::kHttpsScheme) &&
      (!carries_token || url::Origin::Create(url_before_redirect)
                             .IsSameOriginWith(redirect_info.new_url))) {
    return;
  }
  // Deleting the loader here is allowed, and stops the redirect.
  loader_.reset();
  Finish(std::string());
}

void RegistryDigestFetch::OnBody(std::optional<std::string> body) {
  Response response;
  const network::mojom::URLResponseHead* head = loader_->ResponseInfo();
  if (head && head->headers) {
    response.status = head->headers->response_code();
    response.content_digest =
        head->headers->GetNormalizedHeader("Docker-Content-Digest");
    response.challenge = head->headers->GetNormalizedHeader("WWW-Authenticate");
  }
  response.body = std::move(body);
  loader_.reset();
  if (response.status == 0) {
    // reqwest's send() error: the whole check has no remote digest.
    Finish(std::string());
    return;
  }
  switch (step_) {
    case Step::kHead:
      if (response.status == kUnauthorized) {
        FetchToken(response, Step::kHeadWithToken);
        return;
      }
      AfterHead(response);
      return;
    case Step::kHeadWithToken:
      AfterHead(response);
      return;
    case Step::kGetAfter405:
      if (response.status == kUnauthorized && !token_) {
        FetchToken(response, Step::kGetAfter405WithToken);
        return;
      }
      AfterFirst(response);
      return;
    case Step::kGetAfter405WithToken:
      AfterFirst(response);
      return;
    case Step::kGet:
      if (response.status == kUnauthorized && !token_) {
        FetchToken(response, Step::kGetWithToken);
        return;
      }
      FromGet(response);
      return;
    case Step::kGetWithToken:
      FromGet(response);
      return;
    case Step::kToken:
      OnToken(response);
      return;
  }
  NOTREACHED();
}

void RegistryDigestFetch::AfterHead(const Response& response) {
  if (response.status == kMethodNotAllowed) {
    Send(Step::kGetAfter405);
    return;
  }
  AfterFirst(response);
}

void RegistryDigestFetch::AfterFirst(const Response& response) {
  if (!IsSuccess(response.status)) {
    Finish(std::string());
    return;
  }
  if (response.content_digest) {
    Finish(*response.content_digest);
    return;
  }
  Send(Step::kGet);
}

void RegistryDigestFetch::FromGet(const Response& response) {
  if (!IsSuccess(response.status)) {
    Finish(std::string());
    return;
  }
  if (response.content_digest) {
    Finish(*response.content_digest);
    return;
  }
  std::optional<base::Value> manifest;
  if (response.body) {
    manifest = ParseJson(*response.body);
  }
  std::optional<std::string> digest;
  if (manifest) {
    digest = ExtractDigest(*manifest);
  }
  Finish(digest.value_or(std::string()));
}

void RegistryDigestFetch::FetchToken(const Response& response, Step then) {
  std::optional<std::map<std::string, std::string>> challenge;
  if (response.challenge) {
    challenge = ParseBearerChallenge(*response.challenge);
  }
  if (challenge) {
    token_url_ = RegistryTokenUrl(*challenge, ref_);
  }
  if (!token_url_.is_valid()) {
    Finish(std::string());
    return;
  }
  after_token_ = then;
  Send(Step::kToken);
}

void RegistryDigestFetch::OnToken(const Response& response) {
  // error_for_status, then the JSON's token (apple.rs:850-865).
  std::optional<std::string> token;
  if (IsSuccess(response.status) && response.body) {
    token = RegistryTokenFromBody(*response.body);
  }
  if (!token) {
    Finish(std::string());
    return;
  }
  token_ = std::move(token);
  Send(after_token_);
}

void RegistryDigestFetch::Finish(std::string digest) {
  weak_factory_.InvalidateWeakPtrs();
  loader_.reset();
  token_.reset();
  // `this` may be deleted by `done_`.
  std::move(done_).Run(std::move(digest));
}

}  // namespace magican::runtime
