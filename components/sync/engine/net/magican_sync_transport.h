// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_SYNC_ENGINE_NET_MAGICAN_SYNC_TRANSPORT_H_
#define COMPONENTS_SYNC_ENGINE_NET_MAGICAN_SYNC_TRANSPORT_H_

#include <memory>
#include <string>

#include "base/functional/callback.h"
#include "components/sync/engine/net/server_connection_manager.h"

namespace syncer {

// Magican: the one place where Magican profile sync leaves Chromium's sync
// engine. The engine runs in Chromium's account-less "local sync" mode, but
// instead of the in-process LoopbackServer every sync protocol request goes to
// the user's Magican sync hub through this interface (see
// plans/work/out/design-C1arch-profile-sync.md, §4 "Browser seam").
//
// The interface carries no credential and no URL on purpose: the engine never
// holds a Google OAuth token in this mode, and only the implementation (slice
// F2, under chrome/browser/magican/sync/) knows the route (the verified iroh
// lease origin or the engine's loopback origin), its runtime-only token, and
// the lease generation it must fence on. The bodies are opaque to it: they are
// serialized sync_pb protos, and every encryptable specifics is already Nigori
// ciphertext when it gets here.
//
// Threading: built by a MagicanSyncTransportGetter on the sync engine's
// sequence, then used and destroyed there. Post() is called only on that
// sequence and never concurrently with itself. Abort() may be called from any
// thread, including while Post() is blocked. Anything the getter binds on the
// UI thread must be safe to hand to that sequence (as HttpBridgeFactory does
// with a PendingSharedURLLoaderFactory).
class MagicanSyncTransport {
 public:
  virtual ~MagicanSyncTransport() = default;

  // Sends `request_body`, a serialized sync_pb::ClientToServerMessage, to the
  // hub's command endpoint, and blocks until the hub answers or the request
  // fails. Blocking is expected: this runs on the sync engine's own sequence,
  // like HttpBridge::MakeSynchronousPost().
  //
  // Returns, using the HttpResponse helpers:
  //   - ForHttpStatusCode(200) with `response_body` set to the serialized
  //     sync_pb::ClientToServerResponse when the hub answered;
  //   - ForHttpStatusCode(status) for any other HTTP status from the hub;
  //   - ForNetError(error) when the hub could not be reached (no lease, lease
  //     generation changed, connection refused, aborted). The engine then backs
  //     off and keeps the changes queued.
  // Implementations must fail closed: with no verified route, return
  // ForNetError() rather than trying any other origin.
  virtual HttpResponse Post(const std::string& request_body,
                            std::string* response_body) = 0;

  // Called when the sync engine shuts down, from a foreign thread, while a
  // lock is held: it must not block. Abort is sticky: it can land just before
  // Post() starts, so once it has been called the in-flight Post() and every
  // later one must return ForNetError(net::ERR_ABORTED) promptly (as
  // HttpBridge does with its aborted flag).
  virtual void Abort() = 0;
};

// Builds the transport for one sync engine run. Run once, on the sync engine's
// sequence, from EngineComponentsFactory::BuildConnectionManager(). Must not
// return null: with no route available, return a transport whose Post() fails
// with ForNetError().
using MagicanSyncTransportGetter =
    base::OnceCallback<std::unique_ptr<MagicanSyncTransport>()>;

// What the embedder hands to SyncServiceImpl: it is run once per engine start.
using CreateMagicanSyncTransport =
    base::RepeatingCallback<std::unique_ptr<MagicanSyncTransport>()>;

}  // namespace syncer

#endif  // COMPONENTS_SYNC_ENGINE_NET_MAGICAN_SYNC_TRANSPORT_H_
