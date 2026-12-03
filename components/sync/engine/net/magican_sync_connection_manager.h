// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_SYNC_ENGINE_NET_MAGICAN_SYNC_CONNECTION_MANAGER_H_
#define COMPONENTS_SYNC_ENGINE_NET_MAGICAN_SYNC_CONNECTION_MANAGER_H_

#include <memory>
#include <string>

#include "base/memory/raw_ptr.h"
#include "components/sync/engine/cancelation_signal.h"
#include "components/sync/engine/net/server_connection_manager.h"

namespace syncer {

class MagicanSyncTransport;

// Magican: the token-less ServerConnectionManager used by account-less Magican
// profile sync. Unlike SyncServerConnectionManager it needs no OAuth access
// token (it never answers 401 on its own) and never forwards one: every
// PostBuffer() goes, unchanged, to the injected MagicanSyncTransport.
class MagicanSyncConnectionManager : public ServerConnectionManager,
                                     public CancelationSignal::Observer {
 public:
  // `transport` and `cancelation_signal` must not be null, and the latter must
  // outlive this object.
  MagicanSyncConnectionManager(std::unique_ptr<MagicanSyncTransport> transport,
                               CancelationSignal* cancelation_signal);

  MagicanSyncConnectionManager(const MagicanSyncConnectionManager&) = delete;
  MagicanSyncConnectionManager& operator=(const MagicanSyncConnectionManager&) =
      delete;

  ~MagicanSyncConnectionManager() override;

  // Five minutes. A hub command that asks to poll sooner is raised to this.
  base::TimeDelta GetMinPollInterval() const override;

  // CancelationSignal::Observer:
  void OnCancelationSignalReceived() override;

 protected:
  // ServerConnectionManager:
  HttpResponse PostBuffer(
      const std::string& buffer_in,
      std::string* buffer_out,
      const signin::AccessTokenInfo& access_token_info) override;

 private:
  const std::unique_ptr<MagicanSyncTransport> transport_;

  // Signalled when the engine shuts down; an in-flight post is then aborted.
  const raw_ptr<CancelationSignal> cancelation_signal_;
};

}  // namespace syncer

#endif  // COMPONENTS_SYNC_ENGINE_NET_MAGICAN_SYNC_CONNECTION_MANAGER_H_
