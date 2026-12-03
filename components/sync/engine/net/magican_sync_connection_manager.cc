// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/sync/engine/net/magican_sync_connection_manager.h"

#include <cstdint>
#include <utility>

#include "base/check.h"
#include "base/time/time.h"
#include "components/sync/engine/net/magican_sync_transport.h"
#include "third_party/abseil-cpp/absl/cleanup/cleanup.h"

namespace syncer {

MagicanSyncConnectionManager::MagicanSyncConnectionManager(
    std::unique_ptr<MagicanSyncTransport> transport,
    CancelationSignal* cancelation_signal)
    : transport_(std::move(transport)),
      cancelation_signal_(cancelation_signal) {
  CHECK(transport_);
  CHECK(cancelation_signal_);
}

MagicanSyncConnectionManager::~MagicanSyncConnectionManager() = default;

base::TimeDelta MagicanSyncConnectionManager::GetMinPollInterval() const {
  return base::Minutes(5);
}

void MagicanSyncConnectionManager::OnCancelationSignalReceived() {
  // Runs on the thread that signals, with the signal's lock held, and only
  // while PostBuffer() has this registered. MagicanSyncTransport::Abort() must
  // not block.
  transport_->Abort();
}

HttpResponse MagicanSyncConnectionManager::PostBuffer(
    const std::string& buffer_in,
    std::string* buffer_out,
    const signin::AccessTokenInfo& /*access_token_info*/) {
  // The access token is ignored on purpose: account-less sync has none, and a
  // Google token must never reach the Magican hub even if one were present.
  buffer_out->clear();

  // Same shape as SyncServerConnectionManager: do not start a post once the
  // engine is shutting down, and abort the post if shutdown starts during it.
  if (!cancelation_signal_->TryRegisterHandler(this)) {
    return HttpResponse::ForUnspecifiedError();
  }
  absl::Cleanup auto_unregister = [this] {
    cancelation_signal_->UnregisterHandler(this);
  };

  HttpResponse response = transport_->Post(buffer_in, buffer_out);

  // A transport that returns an uninitialized response would otherwise reach
  // ServerConnectionErrorAsSyncerError() with NONE, which is NOTREACHED().
  if (response.server_status == HttpResponse::NONE) {
    response = HttpResponse::ForUnspecifiedError();
  }

  if (response.server_status == HttpResponse::SERVER_CONNECTION_OK) {
    response.content_length = static_cast<int64_t>(buffer_out->size());
  } else {
    // The syncer ignores the body of a failed post; do not keep a partial one.
    buffer_out->clear();
  }
  return response;
}

}  // namespace syncer
