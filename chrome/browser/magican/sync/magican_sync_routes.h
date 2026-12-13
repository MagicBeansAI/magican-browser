// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_ROUTES_H_
#define CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_ROUTES_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/callback_list.h"
#include "base/memory/ref_counted_delete_on_sequence.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/synchronization/lock.h"
#include "base/task/sequenced_task_runner.h"
#include "base/thread_annotations.h"
#include "build/build_config.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "net/http/http_request_headers.h"
#include "services/network/public/mojom/network_context.mojom.h"
#include "url/gurl.h"

namespace network {
class PendingSharedURLLoaderFactory;
class SharedURLLoaderFactory;
}  // namespace network

#if BUILDFLAG(IS_MAC)
namespace magican::iroh {
class VerifiedPipeLease;
}
#endif

namespace magican::sync {

// Where one local profile's sync requests go: the hub route chosen for it
// (local or pipe), resolved on the UI thread and read by the sync engine's
// transport on its own sequence. Fails closed: with no verified route there
// is no request, and the other route is never tried.
//
// The UI thread owns the network side: one private, cache-less, direct
// (proxy-less) network context per route, as Edge's pipe uses, and for the
// pipe one per lease generation, retired with CloseAllConnections() while the
// old lease is held. The transport gets a cross-thread clone of the route's
// URL loader factory for each request, plus the URL, the headers and, for the
// pipe, the lease it must fence on.
//
// Also the profile's sync status for the sync page: a hub 401 (which the
// engine reports as CONNECTION_AUTH_ERROR) is "Sync paused".
class MagicanSyncRoutes
    : public base::RefCountedDeleteOnSequence<MagicanSyncRoutes> {
 public:
  enum class Status {
    // No request has finished yet.
    kStarting,
    // The hub answered.
    kOk,
    // The hub refused this client (HTTP 401): no `browser_sync` capability,
    // no membership, or a retired local token. "Sync paused".
    kPaused,
    // No verified route, or the request did not reach the hub. "Sync paused:
    // can't reach <server>". Changes stay queued.
    kUnreachable,
  };

  // One request's route, taken on the sync sequence.
  struct Request {
    Request();
    Request(Request&&);
    Request& operator=(Request&&);
    ~Request();

    GURL url;
    net::HttpRequestHeaders headers;
    std::unique_ptr<network::PendingSharedURLLoaderFactory> factory;
#if BUILDFLAG(IS_MAC)
    // The pipe's lease. The response counts only if it is still live after
    // the request: a new generation means the hub may have changed.
    scoped_refptr<iroh::VerifiedPipeLease> lease;
#endif
  };

  // UI thread.
  explicit MagicanSyncRoutes(SyncSettings settings);
  MagicanSyncRoutes(const MagicanSyncRoutes&) = delete;
  MagicanSyncRoutes& operator=(const MagicanSyncRoutes&) = delete;

  // UI thread: (re)resolves the route from the local endpoint or the Edge
  // pipe lease. Cheap when nothing changed.
  void Refresh();

  // Any thread: the route for one command request, or nullopt (fail closed).
  // When there is none, a Refresh() is posted to the UI thread, so the
  // engine's retry finds a route that came up meanwhile.
  std::optional<Request> TakeRequest();

  // Any thread: the same route, for one absolute hub path under
  // `/api/magician/v2/browser-sync/` (the registry and the long-poll). A path
  // outside that allowlist is nullopt and does not try the other route. The
  // sync profile id in `settings()` is not put on the wire: `path` is.
  std::optional<Request> TakeRequestForPath(
      std::string_view path,
      std::optional<uint64_t> expected_revision = std::nullopt);

  // Pin a multi-request native exchange to the same endpoint and credentials.
  uint64_t route_revision() const;

  // Any thread: the outcome of a request, and a Refresh() after a failure.
  void ReportHttpStatus(int http_status);
  void ReportUnreachable();

  // Any thread.
  Status status() const;
  // The server for the unreachable message: the route's origin host, or
  // "your Magician server" when none is known.
  std::string ServerLabel() const;
  const SyncSettings& settings() const { return settings_; }

 private:
  friend class base::RefCountedDeleteOnSequence<MagicanSyncRoutes>;
  friend class base::DeleteHelper<MagicanSyncRoutes>;

  struct Route;
  struct Network {
    Network();
    ~Network();
    mojo::Remote<network::mojom::NetworkContext> context;
    scoped_refptr<network::SharedURLLoaderFactory> cross_thread_factory;
#if BUILDFLAG(IS_MAC)
    // Keeps the lease's loopback port reserved until the context is gone.
    scoped_refptr<iroh::VerifiedPipeLease> lease;
#endif
  };

  ~MagicanSyncRoutes();

  void PostRefreshLocked() EXCLUSIVE_LOCKS_REQUIRED(lock_);
  std::optional<Request> TakeLocked(std::string_view path)
      EXCLUSIVE_LOCKS_REQUIRED(lock_);
  // UI thread.
  std::unique_ptr<Network> CreateNetwork();
  void RetireNetwork(std::unique_ptr<Network> network);

  const SyncSettings settings_;
  const scoped_refptr<base::SequencedTaskRunner> ui_task_runner_;

  mutable base::Lock lock_;
  // The resolved route; replaced on the UI thread only, read under lock_.
  std::unique_ptr<Route> route_ GUARDED_BY(lock_);
  uint64_t route_revision_ GUARDED_BY(lock_) = 0;
  Status status_ GUARDED_BY(lock_) = Status::kStarting;
  bool refresh_posted_ GUARDED_BY(lock_) = false;

  // UI thread only.
  std::unique_ptr<Network> network_;
  uint64_t network_generation_ = 0;
  base::CallbackListSubscription endpoint_subscription_;
  SEQUENCE_CHECKER(ui_sequence_checker_);
  base::WeakPtrFactory<MagicanSyncRoutes> weak_factory_{this};
};

}  // namespace magican::sync

#endif  // CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_ROUTES_H_
