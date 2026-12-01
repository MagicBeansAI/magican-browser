// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_HEALTH_WAIT_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_HEALTH_WAIT_H_

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/types/expected.h"
#include "url/gurl.h"

namespace net {
class HttpResponseHeaders;
struct RedirectInfo;
}  // namespace net

namespace network {
class SharedURLLoaderFactory;
class SimpleURLLoader;
namespace mojom {
class URLResponseHead;
}  // namespace mojom
}  // namespace network

namespace magican::runtime {

// Tauri's setup health waits (setup.rs:1264-1363): a GET every two seconds,
// each with a three second limit and no redirects followed, until a 2xx or
// the deadline. UI thread.
//
// kLocal is wait_for_health. kRemote is wait_for_remote_health: a redirect
// to Cloudflare Access also ends the wait, as "access enrollment required",
// and a timeout names the last HTTP status. The browser sends no Cloudflare
// Access credentials (edge_client::authorize_outer_http stays Tauri's with
// Edge enrollment).
class SetupHealthWait {
 public:
  enum class Mode { kLocal, kRemote };
  // The value is whether Cloudflare Access enrollment is required.
  using Done = base::OnceCallback<void(base::expected<bool, std::string>)>;

  SetupHealthWait(scoped_refptr<network::SharedURLLoaderFactory> factory,
                  GURL url,
                  base::TimeDelta timeout,
                  Mode mode,
                  Done done);
  SetupHealthWait(const SetupHealthWait&) = delete;
  SetupHealthWait& operator=(const SetupHealthWait&) = delete;
  ~SetupHealthWait();

  // Runs `done` once, later. `this` may be deleted from `done`.
  void Start();

 private:
  void Attempt();
  void OnRedirect(const GURL& url_before_redirect,
                  const net::RedirectInfo& redirect_info,
                  const network::mojom::URLResponseHead& response_head,
                  std::vector<std::string>* removed_headers);
  void OnHeaders(scoped_refptr<net::HttpResponseHeaders> headers);
  void RetryLater();
  void Finish(base::expected<bool, std::string> result);

  const scoped_refptr<network::SharedURLLoaderFactory> factory_;
  const GURL url_;
  const base::TimeDelta timeout_;
  const Mode mode_;
  Done done_;
  base::TimeTicks deadline_;
  std::optional<int> last_status_;
  std::unique_ptr<network::SimpleURLLoader> loader_;
  base::OneShotTimer retry_timer_;
  base::WeakPtrFactory<SetupHealthWait> weak_factory_{this};
};

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_HEALTH_WAIT_H_
