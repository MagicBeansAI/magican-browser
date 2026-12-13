// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_HUB_H_
#define CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_HUB_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback_forward.h"
#include "base/memory/scoped_refptr.h"
#include "base/time/time.h"
#include "base/values.h"

class GURL;

namespace magican::sync {

class MagicanSyncRoutes;

// One registry or long-poll response. The body is parsed only when the final
// URL is still the route's origin, the pipe lease (if any) was alive when the
// body arrived, and the body is a JSON object. Nothing here is logged: a
// bearer or a sync code must never be written out.
struct HubResponse {
  int net_error = -1;
  int http_status = 0;
  base::TimeDelta retry_after;
  // A redirect, a final URL off the origin, a dead pipe lease, or a body that
  // is not a JSON object. `json` is then empty.
  bool rejected = false;
  std::optional<base::DictValue> json;
};

// Destroying the request cancels the load and drops the callback.
class HubRequest {
 public:
  virtual ~HubRequest() = default;
  virtual void Cancel() = 0;
};

// UI thread. `path` is an absolute hub path (see TakeRequestForPath). `body`
// is sent only when non-empty, as JSON. `done` runs on the UI thread, including
// when the route cannot take the request: the response is then rejected and
// this returns null. Fail closed: no other route is tried. Cancelling the
// returned request drops `done`.
// `update_route_status` writes HTTP success and transport failure onto the
// shared data-plane status. The long-poll passes false: a wait is not a
// command, and a 200 with a bad body must not mark sync healthy.
std::unique_ptr<HubRequest> StartHubRequest(
    scoped_refptr<MagicanSyncRoutes> routes,
    std::string_view method,
    std::string path,
    std::string body,
    base::TimeDelta timeout,
    base::OnceCallback<void(HubResponse)> done,
    bool update_route_status = true,
    std::optional<uint64_t> expected_route_revision = std::nullopt);

}  // namespace magican::sync

#endif  // CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_HUB_H_
