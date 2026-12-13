// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_CONNECT_ROUTE_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_CONNECT_ROUTE_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "url/gurl.h"

namespace magican::runtime {

inline constexpr char kConnectBackendKey[] = "MAGICIAN_CONNECT_BACKEND";
inline constexpr char kConnectRemoteKey[] = "MAGICIAN_CONNECT_REMOTE_URL";

struct ConnectRouteSelection {
  std::string backend;
  std::string remote_url;
};

std::optional<ConnectRouteSelection> ParseConnectRouteSelection(
    const base::DictValue& args);

using ConnectRouteCommit =
    base::OnceCallback<base::expected<void, std::string>()>;

// Read only on the runtime sequence. Credentials stay inside the native
// tunnel operation and never enter a Settings reply.
struct ConnectRouteSettings {
  ConnectRouteSettings();
  ConnectRouteSettings(ConnectRouteSettings&&);
  ConnectRouteSettings& operator=(ConnectRouteSettings&&);
  ~ConnectRouteSettings();

  std::string host;
  std::string selected_backend;
  uint16_t local_port = 3002;
  uint16_t container_port = 13002;
  GURL remote_origin;
  std::string management_message;
  GURL api_endpoint;
  std::string authorization;

  // Mutation only. The service and local env edit have been validated
  // before any health check or tunnel request can run.
  GURL target_origin;
  std::string target_service;
  ConnectRouteCommit commit;
};

base::expected<ConnectRouteSettings, std::string> ReadConnectRouteSettings(
    const std::optional<ConnectRouteSelection>& selection);

// Whether the exact managed Google callback is present in this ingress.
bool HasConnectGoogleCallback(const base::ListValue& ingress,
                              std::string_view host);

// Keeps the tunnel config and every other ingress rule intact. Health, API,
// and the optional Google callback move together. The host rule must already
// point to :3017. Every rule managed by the switch must be unique.
// Every managed path must reach its own row before any possible shadow.
// With rewrite false, checks only that Cloudflare published the selection.
bool ConfigureConnectIngress(base::ListValue& ingress,
                             std::string_view host,
                             std::string_view service,
                             bool rewrite,
                             bool require_google_callback = false);

GURL ConnectRemoteOrigin(std::string_view raw, std::string_view connect_host);
GURL ConnectLoopbackOrigin(uint16_t port);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONNECT_ROUTE_H_
