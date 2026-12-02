// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_REGISTRY_DIGEST_FETCH_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_REGISTRY_DIGEST_FETCH_H_

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/magican/runtime/image_update.h"
#include "url/gurl.h"

namespace net {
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

// remote_oci_digest (container/apple.rs:669-866), check_for_updates'
// remote digest for Docker and Apple Container alike (Docker since self r1
// I2), over SimpleURLLoader. UI thread.
//
// HEAD the manifest; on 401 fetch an anonymous pull token from the
// challenge's realm and HEAD again; on 405 GET instead. The
// Docker-Content-Digest header is the digest; without it, GET the manifest
// and take that header or ManifestBodyDigest, the SHA-256 of the body's
// exact bytes (slice 4 self r2 m2; Tauri took a digest found inside the
// body). A body over the cap is unknown. No cookies or user
// credentials are sent. The registry's token is held only for this fetch
// and is never logged. A redirect is followed only to https, and with a
// token only within the origin. Each request has Tauri's 20 s limit; a
// manifest body is capped at 1 MiB and a token body at 64 KiB.
class RegistryDigestFetch {
 public:
  // The digest, or empty on any failure, as Tauri's unwrap_or_default.
  using Done = base::OnceCallback<void(std::string digest)>;

  RegistryDigestFetch(scoped_refptr<network::SharedURLLoaderFactory> factory,
                      OciImageRef ref,
                      Done done);
  RegistryDigestFetch(const RegistryDigestFetch&) = delete;
  RegistryDigestFetch& operator=(const RegistryDigestFetch&) = delete;
  ~RegistryDigestFetch();

  // Runs `done` once, later. `this` may be deleted from `done`.
  void Start();

 private:
  // Which request is in flight. The ones after a token was fetched for a
  // 401 differ from their first try only in what a 401 means.
  enum class Step {
    kHead,
    kHeadWithToken,
    kGetAfter405,
    kGetAfter405WithToken,
    kGet,
    kGetWithToken,
    kToken,
  };

  // One answer: its status, the two headers read, and its body.
  struct Response;

  void Send(Step step);
  void OnRedirect(const GURL& url_before_redirect,
                  const net::RedirectInfo& redirect_info,
                  const network::mojom::URLResponseHead& response_head,
                  std::vector<std::string>* removed_headers);
  void OnBody(std::optional<std::string> body);
  // After the HEAD, with or without a token: a 405 tries GET.
  void AfterHead(const Response& response);
  // After the first answer that is not a 401 or a 405 (apple.rs:729-742).
  void AfterFirst(const Response& response);
  // remote_digest_from_get_response (apple.rs:761-784).
  void FromGet(const Response& response);
  // bearer_token_for_challenge (apple.rs:820-866), then `then` with it.
  void FetchToken(const Response& response, Step then);
  void OnToken(const Response& response);
  void Finish(std::string digest);

  const scoped_refptr<network::SharedURLLoaderFactory> factory_;
  const OciImageRef ref_;
  const GURL manifest_url_;
  Done done_;
  Step step_ = Step::kHead;
  Step after_token_ = Step::kHeadWithToken;
  GURL token_url_;
  std::optional<std::string> token_;
  std::unique_ptr<network::SimpleURLLoader> loader_;
  base::WeakPtrFactory<RegistryDigestFetch> weak_factory_{this};
};

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_REGISTRY_DIGEST_FETCH_H_
