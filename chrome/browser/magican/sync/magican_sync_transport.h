// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_TRANSPORT_H_
#define CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_TRANSPORT_H_

#include <string>

#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/synchronization/lock.h"
#include "base/thread_annotations.h"
#include "components/sync/engine/net/magican_sync_transport.h"

namespace syncer {
class HttpBridge;
}

namespace magican::sync {

class MagicanSyncRoutes;

// syncer::MagicanSyncTransport on the profile's hub route (slice F2). Each
// Post() takes the route from MagicanSyncRoutes (or fails closed with a net
// error), and sends the serialized ClientToServerMessage with syncer's own
// HttpBridge: gzip, no cookies, no cache, the blocking wait sync expects. The
// hub's answer comes back as its HTTP status; 401 is reported as "Sync
// paused". On the pipe the response counts only if the lease it went out on is
// still live afterwards (generation fencing).
//
// Built and used on the sync engine's sequence; Abort() from any thread.
class MagicanSyncTransportImpl : public syncer::MagicanSyncTransport {
 public:
  MagicanSyncTransportImpl(scoped_refptr<MagicanSyncRoutes> routes,
                           std::string user_agent,
                           base::RepeatingClosure cycle_succeeded =
                               base::RepeatingClosure());
  MagicanSyncTransportImpl(const MagicanSyncTransportImpl&) = delete;
  MagicanSyncTransportImpl& operator=(const MagicanSyncTransportImpl&) = delete;
  ~MagicanSyncTransportImpl() override;

  // syncer::MagicanSyncTransport:
  syncer::HttpResponse Post(const std::string& request_body,
                            std::string* response_body) override;
  void Abort() override;

 private:
  const scoped_refptr<MagicanSyncRoutes> routes_;
  const std::string user_agent_;
  // Run on a cycle's successful exchange (the last_synced_ms
  // reporter). Safe to call from this sequence; it sequences
  // itself.
  const base::RepeatingClosure cycle_succeeded_;

  base::Lock lock_;
  bool aborted_ GUARDED_BY(lock_) = false;
  // The request in flight, for Abort().
  scoped_refptr<syncer::HttpBridge> bridge_ GUARDED_BY(lock_);
};

}  // namespace magican::sync

#endif  // CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_TRANSPORT_H_
