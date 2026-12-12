// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_ENDPOINT_H_
#define CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_ENDPOINT_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/callback_list.h"
#include "base/functional/callback_forward.h"
#include "url/gurl.h"

namespace magican::sync {

// The local sync hub: the engine on this Mac, reached on loopback with a
// runtime-only token. The engine hands both over with Magican.setSyncEndpoint
// on its verified browser.sock control connection (C1 ruling); they live only
// in this process's memory: never in prefs, a URL or a log.
struct LocalSyncEndpoint {
  // http://127.0.0.1:<port> or http://[::1]:<port>.
  GURL origin;
  // 64 lowercase hex characters.
  std::string token;
};

// Validates Magican.setSyncEndpoint's params. Both empty (`null` on the
// wire): local sync is off. Returns false, and changes nothing, for anything
// else that is not a loopback http origin with a port and no path, plus a
// well-formed token.
bool ParseLocalSyncEndpoint(std::string_view origin,
                            std::string_view token,
                            std::optional<LocalSyncEndpoint>* out);

// UI thread. Replaces the endpoint (nullopt: none) and notifies observers.
void SetLocalSyncEndpoint(std::optional<LocalSyncEndpoint> endpoint);

// UI thread.
std::optional<LocalSyncEndpoint> GetLocalSyncEndpoint();
uint64_t GetLocalSyncEndpointGeneration();

// UI thread. Runs `changed` after every SetLocalSyncEndpoint().
base::CallbackListSubscription AddLocalSyncEndpointObserver(
    base::RepeatingClosure changed);

}  // namespace magican::sync

#endif  // CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_ENDPOINT_H_
