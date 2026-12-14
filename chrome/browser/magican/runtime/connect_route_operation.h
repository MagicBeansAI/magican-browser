// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_CONNECT_ROUTE_OPERATION_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_CONNECT_ROUTE_OPERATION_H_

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/runtime/connect_route.h"

namespace base {
class SequencedTaskRunner;
}

namespace net {
class HttpResponseHeaders;
struct RedirectInfo;
}

namespace network {
class SharedURLLoaderFactory;
class SimpleURLLoader;
namespace mojom {
class URLResponseHead;
}
}

namespace magican::runtime {

// One browser-process status read or mutation. The lifecycle service holds
// its lease for the mutation through health, verification and the env commit.
class ConnectRouteOperation {
 public:
  using Result = base::expected<base::DictValue, std::string>;
  using Done = base::OnceCallback<void(Result)>;

  ConnectRouteOperation(
      scoped_refptr<network::SharedURLLoaderFactory> factory,
      scoped_refptr<base::SequencedTaskRunner> file_runner,
      std::optional<ConnectRouteSelection> selection,
      Done done);
  ~ConnectRouteOperation();

  void Start();

 private:
  enum class CloudflareStep { kRead, kWrite, kVerify };
  using HealthReply = base::OnceCallback<void(std::string)>;

  void OnSettings(base::expected<ConnectRouteSettings, std::string> settings);
  void ReadHealth(size_t position);
  void OnReadHealth(size_t position, std::string label);
  void OnTargetHealth(std::string label);
  void Probe(const GURL& origin, HealthReply reply);
  void OnProbeHeaders(scoped_refptr<net::HttpResponseHeaders> headers);
  void SendCloudflare(CloudflareStep step, std::string upload = {});
  void OnCloudflare(CloudflareStep step, std::optional<std::string> body);
  void OnCloudflareRedirect(CloudflareStep step,
                            const GURL& from,
                            const net::RedirectInfo& redirect,
                            const network::mojom::URLResponseHead& response,
                            std::vector<std::string>* removed_headers);
  void OnProbeRedirect(const GURL& from,
                        const net::RedirectInfo& redirect,
                        const network::mojom::URLResponseHead& response,
                        std::vector<std::string>* removed_headers);
  void OnCommit(base::expected<void, std::string> result);
  void Finish(Result result);

  scoped_refptr<network::SharedURLLoaderFactory> factory_;
  scoped_refptr<base::SequencedTaskRunner> file_runner_;
  const std::optional<ConnectRouteSelection> selection_;
  Done done_;
  std::optional<ConnectRouteSettings> settings_;
  // The initial tunnel read pins an installed callback through confirmation.
  bool require_google_callback_ = false;
  std::array<std::string, 3> health_;
  HealthReply health_reply_;
  std::unique_ptr<network::SimpleURLLoader> loader_;
  base::WeakPtrFactory<ConnectRouteOperation> weak_factory_{this};
};

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONNECT_ROUTE_OPERATION_H_
