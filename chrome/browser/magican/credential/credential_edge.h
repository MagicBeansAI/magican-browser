// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_EDGE_H_
#define CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_EDGE_H_

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/callback.h"
#include "base/values.h"
#include "url/gurl.h"

namespace magican::credential {

// Concrete provider for magican::edge::EdgeCredentialReader on wt/x1-edge
// (edge_service.h). This target does not include that header and does not
// call RegisterEdgeBrowserPlatform. X1 owns registration and configuration
// watching; both need a Profile. Background reads do not prompt. An explicit
// retry or a confirmed mutation may.
class EdgeCredentialProvider {
 public:
  using Callback = base::OnceCallback<void(std::optional<std::string>)>;
  using MutationCallback = base::OnceCallback<void(bool)>;

  virtual ~EdgeCredentialProvider() = default;
  virtual void ReadAuthorizedEdgeProfile(GURL origin, Callback reply) = 0;
  virtual void RetryEdgeProfileAuthorization(GURL origin, Callback reply) = 0;
  // Quiet exact Workspace read. Unsupported providers fail closed.
  virtual void ReadAuthorizedEdgeWorkspaceProfile(GURL,
                                                   std::string,
                                                   std::string,
                                                   Callback reply) {
    std::move(reply).Run(std::nullopt);
  }
  virtual void StoreEdgeProfile(GURL origin,
                                std::string profile_json,
                                MutationCallback reply) = 0;
  // A secondary Workspace enrollment must not replace the active pairing.
  virtual void StoreEdgeWorkspaceProfile(GURL, std::string,
                                         MutationCallback reply) {
    std::move(reply).Run(false);
  }
  virtual void ReadAuthorizedEngineBearer(GURL origin, Callback reply) = 0;
  virtual void DeleteEdgeProfile(GURL origin,
                                 std::string device_id,
                                 MutationCallback reply) = 0;
};

// The stored JSON when it is a schema-1 Edge profile for `origin`.
// nullopt when the item is corrupt, oversized, or for another origin.
// A single field is not returned on its own.
std::optional<std::string> AcceptedEdgeProfile(const GURL& origin,
                                               std::string_view encoded);

// device_id from an accepted profile. nullopt when the profile is not
// accepted for `origin`.
std::optional<std::string> EdgeProfileDeviceId(const GURL& origin,
                                               std::string_view encoded);
std::optional<std::pair<std::string, std::string>> EdgeProfileScope(
    const GURL& origin, std::string_view encoded);

// Outer gateway headers are bound to the authenticated HTTPS pairing.
// Legacy on-disk provider credentials are translated at this boundary.
using EdgeOuterHeaders = std::vector<std::pair<std::string, std::string>>;

// Validates the HTTP envelope reserved for the gateway. Origin and pairing
// validation remain the responsibility of the profile decoder.
bool ValidEdgeOuterHeaders(const EdgeOuterHeaders& headers);

std::optional<EdgeOuterHeaders> DecodeEdgeGateway(
    const GURL& origin,
    const base::DictValue& fields);

// The legacy item remains readable by Desktop. The separate Keychain account
// binds its gateway revision and header values to this exact bearer.
struct EdgeProfileStorage {
  std::string legacy_json;
  std::string gateway_account;
  std::optional<std::string> gateway_json;
};
std::optional<EdgeProfileStorage> SplitEdgeProfileForStorage(
    const GURL& origin,
    std::string_view encoded);
std::optional<std::string> ComposeEdgeProfileForTransport(
    const GURL& origin,
    std::string_view legacy,
    std::string_view gateway);

struct EdgeProfileForTransport {
  std::string device_id;
  std::string workspace;
  std::string bearer;
  EdgeOuterHeaders outer_headers;
  std::string principal;
};

std::optional<EdgeProfileForTransport> DecodeEdgeProfileForTransport(
    const GURL& origin,
    std::string_view encoded);
std::optional<EdgeOuterHeaders> DecodeEdgeOuterHeaders(
    const GURL& origin,
    std::string_view encoded);
std::optional<EdgeOuterHeaders> ReadEdgeOuterHeaders(const GURL& origin);

}  // namespace magican::credential

#endif  // CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_EDGE_H_
