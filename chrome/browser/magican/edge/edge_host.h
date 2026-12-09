// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EDGE_EDGE_HOST_H_
#define CHROME_BROWSER_MAGICAN_EDGE_EDGE_HOST_H_

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/values.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader_stream_consumer.h"

namespace network {
class SimpleURLLoader;
}

namespace magican::edge {

// Blocking. A missing or unreadable operator marker leaves Tauri as owner.
// This function never writes the marker. The returned lease is held for the
// life of the Edge client.
bool BrowserEdgeSelected(const base::FilePath& runtime_root);
struct HostReadinessTokens {
  bool host = false;
  bool messages = false;
};
HostReadinessTokens CheckHostReadinessTokens(
    const base::FilePath& runtime_root);

struct EdgeOwnershipAttempt {
  base::ScopedFD lease;
  bool browser_selected = false;
};
EdgeOwnershipAttempt AcquireEdgeOwnership(
    const base::FilePath& runtime_root,
    const std::optional<base::FilePath>& run_dir_for_testing = std::nullopt);

struct Invocation;

class HostRequest : private network::SimpleURLLoaderStreamConsumer {
 public:
  using Callback =
      base::OnceCallback<void(std::optional<base::Value>, std::string)>;

  HostRequest(scoped_refptr<network::SharedURLLoaderFactory> factory,
              Callback callback);
  ~HostRequest() override;
  HostRequest(const HostRequest&) = delete;
  HostRequest& operator=(const HostRequest&) = delete;

  // The caller has already checked session and capability admission.
  void Start(const base::FilePath& runtime_root, const Invocation& invocation);
  void StartReadiness(const base::FilePath& runtime_root);

 private:
  struct Credentials {
    std::string host;
    std::string messages;
  };
  static std::optional<Credentials> ReadTokens(const base::FilePath& root,
                                               bool messages);
  void LoadTokens(const base::FilePath& runtime_root, bool messages);
  void OnTokens(std::optional<Credentials> credentials);
  void OnDataReceived(std::string_view chunk,
                      base::OnceClosure resume) override;
  void OnComplete(bool success) override;
  void OnRetry(base::OnceClosure start_retry) override;
  void FinishInvalidRequest();

  const scoped_refptr<network::SharedURLLoaderFactory> factory_;
  Callback callback_;
  std::string path_;
  std::string body_;
  std::string response_;
  size_t response_limit_ = 0;
  bool readiness_ = false;
  base::Time deadline_;
  std::unique_ptr<network::SimpleURLLoader> loader_;
  base::WeakPtrFactory<HostRequest> weak_factory_{this};
};

}  // namespace magican::edge

#endif  // CHROME_BROWSER_MAGICAN_EDGE_EDGE_HOST_H_
