// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_transport.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

#include "base/check.h"
#include "base/task/thread_pool.h"
#include "build/build_config.h"
#include "chrome/browser/magican/sync/magican_sync_routes.h"
#include "components/sync/engine/net/http_bridge.h"
#include "net/base/net_errors.h"
#include "net/http/http_status_code.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/iroh/pipe_supervisor.h"  // nogncheck
#endif

namespace magican::sync {

namespace {
constexpr char kContentType[] = "application/octet-stream";
// The hub budgets 8 MiB of entities, plus the protobuf response overhead.
constexpr size_t kMaxSyncResponseBytes = 16 * 1024 * 1024;
}  // namespace

MagicanSyncTransportImpl::MagicanSyncTransportImpl(
    scoped_refptr<MagicanSyncRoutes> routes,
    std::string user_agent,
    base::RepeatingClosure cycle_succeeded)
    : routes_(std::move(routes)),
      user_agent_(std::move(user_agent)),
      cycle_succeeded_(std::move(cycle_succeeded)) {
  CHECK(routes_);
}

MagicanSyncTransportImpl::~MagicanSyncTransportImpl() = default;

syncer::HttpResponse MagicanSyncTransportImpl::Post(
    const std::string& request_body,
    std::string* response_body) {
  response_body->clear();
  {
    base::AutoLock lock(lock_);
    if (aborted_) {
      return syncer::HttpResponse::ForNetError(net::ERR_ABORTED);
    }
  }

  std::optional<MagicanSyncRoutes::Request> request = routes_->TakeRequest();
  if (!request) {
    // No verified route: fail closed, never another origin. The engine backs
    // off and keeps its changes queued.
    routes_->ReportUnreachable();
    return syncer::HttpResponse::ForNetError(net::ERR_CONNECTION_REFUSED);
  }

  auto bridge = base::MakeRefCounted<syncer::HttpBridge>(
      user_agent_,
      base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock()}),
      std::move(request->factory), /*allow_redirects=*/false,
      kMaxSyncResponseBytes);
  bridge->SetURL(request->url);
  bridge->SetExtraRequestHeaders(request->headers);
  bridge->SetPostPayload(kContentType, static_cast<int>(request_body.size()),
                         request_body.data());
  {
    base::AutoLock lock(lock_);
    // Abort is sticky: it may have landed while the route was taken.
    if (aborted_) {
      return syncer::HttpResponse::ForNetError(net::ERR_ABORTED);
    }
    bridge_ = bridge;
  }

  int net_error = net::OK;
  int http_status = -1;
  const bool reached = bridge->MakeSynchronousPost(&net_error, &http_status);

  {
    base::AutoLock lock(lock_);
    bridge_ = nullptr;
    if (aborted_) {
      return syncer::HttpResponse::ForNetError(net::ERR_ABORTED);
    }
  }

#if BUILDFLAG(IS_MAC)
  // Generation fencing: a lease that died during the request means its hub
  // generation is gone; whatever came back does not count.
  if (request->lease && !request->lease->IsLive()) {
    routes_->ReportUnreachable();
    return syncer::HttpResponse::ForNetError(net::ERR_NETWORK_CHANGED);
  }
#endif

  if (!reached) {
    routes_->ReportUnreachable();
    return syncer::HttpResponse::ForNetError(
        net_error == net::OK ? net::ERR_FAILED : net_error);
  }

  routes_->ReportHttpStatus(http_status);
  // A cycle exchange landed on the hub: the reporter collapses the cycle's
  // exchanges into one last_synced_ms report (best effort, off this
  // sequence, never blocking or pausing sync).
  if (http_status == net::HTTP_OK && !cycle_succeeded_.is_null()) {
    cycle_succeeded_.Run();
  }
  syncer::HttpResponse response =
      syncer::HttpResponse::ForHttpStatusCode(http_status);
  if (http_status == net::HTTP_OK) {
    response_body->assign(bridge->GetResponseContent(),
                          bridge->GetResponseContentLength());
    response.content_length = static_cast<int64_t>(response_body->size());
  }
  return response;
}

void MagicanSyncTransportImpl::Abort() {
  base::AutoLock lock(lock_);
  if (aborted_) {
    return;
  }
  aborted_ = true;
  // HttpBridge::Abort() takes its own lock briefly and signals the waiting
  // Post(); it does not block.
  if (bridge_) {
    bridge_->Abort();
  }
}

}  // namespace magican::sync
