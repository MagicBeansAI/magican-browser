// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_fetch_loader.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/ref_counted.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "base/synchronization/waitable_event.h"
#include "base/thread_annotations.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/net/system_network_context_manager.h"
#include "content/public/browser/browser_thread.h"
#include "net/base/load_flags.h"
#include "net/http/http_response_headers.h"
#include "net/http/http_util.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "net/url_request/redirect_info.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/cpp/simple_url_loader_stream_consumer.h"
#include "services/network/public/mojom/fetch_api.mojom-shared.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "url/gurl.h"

namespace magican::credential {

namespace {

constexpr char kUnreachable[] = "Desktop could not reach the Magican API";
// How long past the loader's own timeout the worker waits for the UI thread.
constexpr base::TimeDelta kWaitMargin = base::Seconds(5);

constexpr net::NetworkTrafficAnnotationTag kCredentialFetchTraffic =
    net::DefineNetworkTrafficAnnotation("magican_credential_fetch", R"(
      semantics {
        sender: "Magican credential broker"
        description: "Sends one Magician API request on behalf of a verified local Magician process or a Magican browser feature, with the engine session or setup token stored for the selected engine."
        trigger: "A verified local Magician process or a Magican browser feature asks for a Magician API request."
        data: "The request's method, path, accept and content-type headers and body, and the stored engine session bearer or setup token for that engine's origin."
        destination: OTHER
        destination_other: "The user's selected Magician engine, usually on loopback."
      }
      policy {
        cookies_allowed: NO
        setting: "Only used after the user has set up Magician."
        policy_exception_justification: "Local Magician integration that the user set up."
      })");

void Wipe(std::string* value) {
  std::ranges::fill(*value, '\0');
  value->clear();
}

// One fetch, shared by the waiting worker and the UI thread. Destroyed on
// the UI thread, where its loader lives.
class Fetch
    : public base::RefCountedThreadSafe<Fetch,
                                        content::BrowserThread::DeleteOnUIThread>,
      public network::SimpleURLLoaderStreamConsumer {
 public:
  struct Result {
    bool failed = true;
    bool too_large = false;
    InboundHttp inbound;
  };

  explicit Fetch(base::TimeDelta budget) : budget_(budget) {}
  Fetch(const Fetch&) = delete;
  Fetch& operator=(const Fetch&) = delete;

  // UI thread.
  void Start(std::unique_ptr<network::ResourceRequest> request,
             std::optional<std::string> body,
             std::string content_type,
             base::RepeatingCallback<bool()> admit) {
    DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
    if (Abandoned()) {
      return;
    }
    SystemNetworkContextManager* manager =
        g_browser_process ? g_browser_process->system_network_context_manager()
                          : nullptr;
    if (!manager) {
      Finish(/*failed=*/true);
      return;
    }
    loader_ = network::SimpleURLLoader::Create(std::move(request),
                                               kCredentialFetchTraffic);
    loader_->SetTimeoutDuration(budget_);
    // A 4xx or 5xx body is the caller's to read, as with NSURLSession.
    loader_->SetAllowHttpErrorResults(true);
    // Unretained: the loader is owned here and never outlives this object.
    loader_->SetOnRedirectCallback(
        base::BindRepeating(&Fetch::OnRedirect, base::Unretained(this)));
    if (body) {
      if (content_type.empty()) {
        loader_->AttachStringForUpload(std::move(*body));
      } else {
        loader_->AttachStringForUpload(std::move(*body), content_type);
      }
    }
    if (Abandoned() || (admit && !admit.Run())) {
      loader_.reset();
      Finish(/*failed=*/true);
      return;
    }
    loader_->DownloadAsStream(manager->GetURLLoaderFactory(), this);
  }

  // UI thread. The worker stopped waiting; drop the request.
  void Cancel() {
    DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
    loader_.reset();
  }

  // Worker. Waits up to `limit`, then takes whatever there is. Later UI
  // callbacks see the fetch abandoned and leave the fields alone.
  Result Take(base::TimeDelta limit, bool* signaled) {
    *signaled = done_.TimedWait(limit);
    base::AutoLock guard(lock_);
    abandoned_ = true;
    Result result;
    result.failed = !*signaled || failed_ || status_ == 0;
    result.too_large = too_large_;
    result.inbound.status = status_;
    result.inbound.headers = std::move(headers_);
    result.inbound.body = std::move(body_);
    return result;
  }

  // network::SimpleURLLoaderStreamConsumer:
  void OnDataReceived(std::string_view chunk,
                      base::OnceClosure resume) override {
    bool stop = false;
    {
      base::AutoLock guard(lock_);
      if (abandoned_) {
        stop = true;
      } else if (chunk.size() > kMaxResponseBodyBytes ||
                 body_.size() > kMaxResponseBodyBytes - chunk.size()) {
        too_large_ = true;
        Wipe(&body_);
        stop = true;
      } else {
        body_.append(chunk);
      }
    }
    if (stop) {
      NoteResponse(loader_->ResponseInfo());
      loader_.reset();
      Finish(/*failed=*/false);
      return;
    }
    std::move(resume).Run();
  }

  void OnComplete(bool success) override {
    NoteResponse(loader_->ResponseInfo());
    loader_.reset();
    Finish(/*failed=*/!success);
  }

  void OnRetry(base::OnceClosure start_retry) override {
    // Retries are never enabled. Treat one as a failed request.
    loader_.reset();
    Finish(/*failed=*/true);
  }

 private:
  friend struct content::BrowserThread::DeleteOnThread<
      content::BrowserThread::UI>;
  friend class base::DeleteHelper<Fetch>;
  ~Fetch() override = default;

  bool Abandoned() {
    base::AutoLock guard(lock_);
    return abandoned_;
  }

  // A redirect is not followed. Its status and Location go back to the
  // caller with no body, which the broker reports as a redirect.
  void OnRedirect(const GURL& /*url_before_redirect*/,
                  const net::RedirectInfo& /*redirect_info*/,
                  const network::mojom::URLResponseHead& response_head,
                  std::vector<std::string>* /*removed_headers*/) {
    NoteResponse(&response_head);
    // Safe here: SimpleURLLoader allows deletion during this callback.
    loader_.reset();
    Finish(/*failed=*/false);
  }

  // The first status line and the three headers the broker reads.
  void NoteResponse(const network::mojom::URLResponseHead* head) {
    if (!head || !head->headers) {
      return;
    }
    base::AutoLock guard(lock_);
    if (abandoned_ || status_ != 0) {
      return;
    }
    status_ = head->headers->response_code();
    for (const char* name : {"content-type", "etag", "location"}) {
      std::optional<std::string> value =
          head->headers->GetNormalizedHeader(name);
      if (value) {
        headers_.emplace_back(name, std::move(*value));
      }
    }
  }

  void Finish(bool failed) {
    base::AutoLock guard(lock_);
    if (complete_) {
      return;
    }
    complete_ = true;
    failed_ = failed;
    done_.Signal();
  }

  const base::TimeDelta budget_;
  // UI thread only.
  std::unique_ptr<network::SimpleURLLoader> loader_;

  base::WaitableEvent done_{base::WaitableEvent::ResetPolicy::MANUAL,
                            base::WaitableEvent::InitialState::NOT_SIGNALED};
  base::Lock lock_;
  bool complete_ GUARDED_BY(lock_) = false;
  bool abandoned_ GUARDED_BY(lock_) = false;
  bool failed_ GUARDED_BY(lock_) = false;
  bool too_large_ GUARDED_BY(lock_) = false;
  int status_ GUARDED_BY(lock_) = 0;
  std::vector<std::pair<std::string, std::string>> headers_ GUARDED_BY(lock_);
  std::string body_ GUARDED_BY(lock_);
};

class UrlLoaderFetchTransport : public FetchTransport {
 public:
  explicit UrlLoaderFetchTransport(base::TimeDelta budget) : budget_(budget) {}

  base::expected<InboundHttp, std::string> Send(
      const OutboundHttp& outbound) override {
    // The loader runs on the UI thread, so waiting there would deadlock.
    DCHECK(!content::BrowserThread::CurrentlyOn(content::BrowserThread::UI));
    const GURL url(outbound.url);
    if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
      return base::unexpected(std::string(kUnreachable));
    }
    auto request = std::make_unique<network::ResourceRequest>();
    request->url = url;
    request->method = outbound.method;
    request->credentials_mode = network::mojom::CredentialsMode::kOmit;
    request->load_flags = net::LOAD_DISABLE_CACHE;
    std::string content_type;
    for (const auto& [name, value] : outbound.headers) {
      if (!net::HttpUtil::IsValidHeaderName(name) ||
          !net::HttpUtil::IsValidHeaderValue(value)) {
        return base::unexpected(std::string(kUnreachable));
      }
      // The upload carries its own Content-Type.
      if (outbound.has_body &&
          base::EqualsCaseInsensitiveASCII(name, "content-type")) {
        content_type = value;
        continue;
      }
      request->headers.SetHeader(name, value);
    }
    std::optional<std::string> body;
    if (outbound.has_body) {
      body = outbound.body;
    }

    auto fetch = base::MakeRefCounted<Fetch>(budget_);
    if (!content::GetUIThreadTaskRunner({})->PostTask(
            FROM_HERE, base::BindOnce(&Fetch::Start, fetch, std::move(request),
                                      std::move(body), std::move(content_type),
                                      outbound.admit))) {
      return base::unexpected(std::string(kUnreachable));
    }
    bool signaled = false;
    Fetch::Result result = fetch->Take(budget_ + kWaitMargin, &signaled);
    if (!signaled) {
      content::GetUIThreadTaskRunner({})->PostTask(
          FROM_HERE, base::BindOnce(&Fetch::Cancel, fetch));
    }
    if (result.too_large) {
      Wipe(&result.inbound.body);
      result.inbound.body.assign(kMaxResponseBodyBytes + 1, '\0');
      result.inbound.status =
          result.inbound.status == 0 ? 200 : result.inbound.status;
      return std::move(result.inbound);
    }
    if (result.failed) {
      Wipe(&result.inbound.body);
      return base::unexpected(std::string(kUnreachable));
    }
    return std::move(result.inbound);
  }

 private:
  const base::TimeDelta budget_;
};

}  // namespace

std::unique_ptr<FetchTransport> CreateUrlLoaderFetchTransport(
    base::TimeDelta budget) {
  return std::make_unique<UrlLoaderFetchTransport>(budget);
}

}  // namespace magican::credential
