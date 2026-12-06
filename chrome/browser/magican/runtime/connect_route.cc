// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/connect_route.h"

#include <algorithm>
#include <limits>
#include <string_view>
#include <utility>

#include "base/base64.h"
#include "base/base64url.h"
#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "chrome/browser/magican/runtime/connect_route_env.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "chrome/browser/magican/runtime/runtime_facts.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/setup_plan.h"

namespace magican::runtime {
namespace {

constexpr std::string_view kHealthPath = "^/health/?$";
constexpr std::string_view kApiPath = "^/api(/.*)?$";
constexpr std::string_view kHostPath = "^/host(/.*)?$";
constexpr size_t kMaxRemoteUrl = 2048;

bool ValidBackend(std::string_view backend) {
  return backend == "local" || backend == "container" || backend == "remote";
}

bool ValidHostname(std::string_view host) {
  if (host.empty() || host.size() > 253) {
    return false;
  }
  const auto labels = base::SplitStringPiece(host, ".", base::KEEP_WHITESPACE,
                                             base::SPLIT_WANT_ALL);
  return std::ranges::all_of(labels, [](std::string_view label) {
    return !label.empty() && label.size() <= 63 && !label.starts_with('-') &&
           !label.ends_with('-') && std::ranges::all_of(label, [](char c) {
             return base::IsAsciiAlphaNumeric(c) || c == '-';
           });
  });
}

bool IsPlainOrigin(const GURL& url) {
  return url.is_valid() && url.has_host() && !url.has_username() &&
         !url.has_password() && !url.has_query() && !url.has_ref() &&
         url.path_piece() == "/";
}

std::optional<uint16_t> PortOrDefault(std::string_view raw, uint16_t fallback) {
  if (raw.empty()) {
    return fallback;
  }
  unsigned value;
  if (!base::StringToUint(raw, &value) || value == 0 ||
      value > std::numeric_limits<uint16_t>::max()) {
    return std::nullopt;
  }
  return static_cast<uint16_t>(value);
}

std::string WithoutSlash(const GURL& origin) {
  return origin.spec().substr(0, origin.spec().size() - 1);
}

bool BrowserHostService(const std::string* service) {
  if (!service) {
    return false;
  }
  const GURL url(*service);
  return IsPlainOrigin(url) && url.SchemeIs("http") &&
         (url.host_piece() == "localhost" || url.host_piece() == "127.0.0.1") &&
         url.EffectiveIntPort() == 3017;
}

bool Identifier(std::string_view value) {
  return !value.empty() && value.size() <= 128 &&
         std::ranges::all_of(value, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_';
         });
}

GURL CloudflareEndpoint(std::string_view connector) {
  std::string decoded;
  if (connector.size() > 4096 ||
      (!base::Base64Decode(connector, &decoded,
                          base::Base64DecodePolicy::kForgiving) &&
       !base::Base64UrlDecode(connector,
                             base::Base64UrlDecodePolicy::IGNORE_PADDING,
                             &decoded))) {
    return {};
  }
  const auto identity = base::JSONReader::ReadDict(decoded, base::JSON_PARSE_RFC);
  if (!identity) {
    return {};
  }
  const auto* account = identity->FindString("a");
  const auto* tunnel = identity->FindString("t");
  if (!account || !tunnel || !Identifier(*account) || !Identifier(*tunnel)) {
    return {};
  }
  return GURL(base::StrCat({"https://api.cloudflare.com/client/v4/accounts/",
                           *account, "/cfd_tunnel/", *tunnel, "/configurations"}));
}

bool ValidApiToken(std::string_view token) {
  return !token.empty() && token.size() <= 4096 &&
         std::ranges::all_of(token, [](char c) {
           return base::IsAsciiAlphaNumeric(c) ||
                  std::string_view("-._~+/=").contains(c);
         });
}

}  // namespace

ConnectRouteSettings::ConnectRouteSettings() = default;
ConnectRouteSettings::ConnectRouteSettings(ConnectRouteSettings&&) = default;
ConnectRouteSettings& ConnectRouteSettings::operator=(ConnectRouteSettings&&) =
    default;
ConnectRouteSettings::~ConnectRouteSettings() = default;

std::optional<ConnectRouteSelection> ParseConnectRouteSelection(
    const base::DictValue& args) {
  const auto* backend = args.FindString("backend");
  const auto* remote = args.FindString("remoteUrl");
  if (!backend || !ValidBackend(*backend) || !remote ||
      remote->size() > kMaxRemoteUrl || args.size() != 2 ||
      (*backend != "remote" && !remote->empty())) {
    return std::nullopt;
  }
  return ConnectRouteSelection{*backend, *remote};
}

GURL ConnectRemoteOrigin(std::string_view raw, std::string_view connect_host) {
  if (raw.empty() || raw.size() > kMaxRemoteUrl) {
    return {};
  }
  const GURL url(raw);
  // A DNS root dot is equivalent for loop detection.
  auto host = url.host_piece();
  if (host.ends_with('.')) {
    host.remove_suffix(1);
  }
  if (!IsPlainOrigin(url) || !url.SchemeIs("https") ||
      base::EqualsCaseInsensitiveASCII(host, connect_host)) {
    return {};
  }
  return url;
}

GURL ConnectLoopbackOrigin(uint16_t port) {
  return GURL(base::StrCat({"http://127.0.0.1:", base::NumberToString(port)}));
}

base::expected<ConnectRouteSettings, std::string> ReadConnectRouteSettings(
    const std::optional<ConnectRouteSelection>& selection) {
  const auto facts = ReadRuntimeFacts();
  const auto support = SupportDirectory(facts.home);
  const bool owns_lifecycle = BrowserOwnsRuntimeLifecycle(support);
  if (selection && !owns_lifecycle) {
    return base::unexpected(kNotOwnerText);
  }
  if (!facts.config_loads) {
    return base::unexpected("Could not read the browser runtime settings.");
  }
  auto env = base::Environment::Create();
  const auto root = RuntimeRootDir(
      [&](std::string_view key) { return env->GetVar(std::string(key)); },
      facts.config,
      facts.home, support);
  if (!root.IsAbsolute() || root.ReferencesParent()) {
    return base::unexpected("The local runtime data folder is invalid.");
  }
  const auto resolved_root = base::MakeAbsoluteFilePath(root);
  if (resolved_root.empty()) {
    return base::unexpected("Set up the local runtime data folder first.");
  }
  const auto values = ReadConnectRouteEnv(resolved_root);
  if (!values) {
    return base::unexpected(values.error());
  }
  const auto get = [&](const char* key) -> std::string_view {
    const auto found = values->find(key);
    return found == values->end() ? std::string_view() : found->second;
  };
  ConnectRouteSettings result;
  result.host = std::string(get("MAGICIAN_CONNECT_HOST"));
  if (result.host.empty()) {
    result.host = std::string(get("MAGICIAN_IOS_HOST"));
  }
  if (result.host.empty() && !get("MAGICIAN_TUNNEL_ZONE").empty()) {
    result.host = base::StrCat({"connect.", get("MAGICIAN_TUNNEL_ZONE")});
  }
  if (!ValidHostname(result.host)) {
    return base::unexpected("Set up a valid public device hostname first.");
  }
  result.selected_backend = base::ToLowerASCII(get(kConnectBackendKey));
  if (result.selected_backend.empty()) {
    result.selected_backend = "local";
  } else if (!ValidBackend(result.selected_backend)) {
    result.selected_backend = "unconfigured";
  }
  const auto local = PortOrDefault(get("MAGICIAN_CONNECT_LOCAL_API_PORT"), 3002);
  const auto container =
      PortOrDefault(get("MAGICIAN_CONNECT_CONTAINER_API_PORT"), 13002);
  if (!local || !container) {
    return base::unexpected("A configured local device-route port is invalid.");
  }
  result.local_port = *local;
  result.container_port = *container;
  result.remote_origin = ConnectRemoteOrigin(get(kConnectRemoteKey), result.host);

  if (!owns_lifecycle) {
    result.management_message =
        "The browser does not own the runtime lifecycle.";
  } else if (!base::EqualsCaseInsensitiveASCII(get("MAGICIAN_TUNNEL_MODE"),
                                                "token")) {
    result.management_message =
        "Switching needs a dashboard-managed token tunnel.";
  } else {
    auto token = get("CLOUDFLARE_API_TOKEN");
    if (token.empty()) {
      token = get("CF_API_TOKEN");
    }
    if (ValidApiToken(token)) {
      result.api_endpoint = CloudflareEndpoint(get("CLOUDFLARED_TOKEN"));
    }
    if (result.api_endpoint.is_valid()) {
      if (selection) {
        result.authorization = base::StrCat({"Bearer ", token});
      }
      result.management_message = "Ready to switch the public device route.";
    } else {
      result.management_message =
          "Cloudflare tunnel credentials are incomplete or invalid.";
    }
  }
  if (!selection) {
    return result;
  }
  if (!result.api_endpoint.is_valid()) {
    return base::unexpected(result.management_message);
  }

  std::optional<std::string> remote_edit;
  if (selection->backend == "remote") {
    if (!selection->remote_url.empty()) {
      result.remote_origin =
          ConnectRemoteOrigin(selection->remote_url, result.host);
    }
    if (!result.remote_origin.is_valid()) {
      return base::unexpected(
          "Enter a direct HTTPS backend origin without a path, query, "
          "credentials or fragment. Choose a different host from the public "
          "endpoint.");
    }
    result.target_origin = result.remote_origin;
    result.target_service = WithoutSlash(result.remote_origin);
    remote_edit = result.target_service;
  } else {
    const auto port = selection->backend == "local" ? *local : *container;
    result.target_origin = ConnectLoopbackOrigin(port);
    result.target_service =
        base::StrCat({"http://localhost:", base::NumberToString(port)});
  }
  auto edit =
      PrepareConnectRouteEnv(resolved_root, selection->backend, remote_edit);
  if (!edit) {
    return base::unexpected(edit.error());
  }
  result.commit = std::move(*edit);
  return result;
}

bool ConfigureConnectIngress(base::ListValue& ingress,
                             std::string_view host,
                             std::string_view service,
                             bool rewrite) {
  base::DictValue* health = nullptr;
  base::DictValue* api = nullptr;
  bool found_host = false;
  for (auto& value : ingress) {
    auto* rule = value.GetIfDict();
    const auto* name = rule ? rule->FindString("hostname") : nullptr;
    if (!name || !base::EqualsCaseInsensitiveASCII(*name, host)) {
      continue;
    }
    const auto* path = rule->FindString("path");
    if (!path) {
      continue;
    }
    if (*path == kHostPath) {
      if (found_host || !BrowserHostService(rule->FindString("service"))) {
        return false;
      }
      found_host = true;
    } else if (*path == kHealthPath) {
      if (health) {
        return false;
      }
      health = rule;
    } else if (*path == kApiPath) {
      if (api) {
        return false;
      }
      api = rule;
    }
  }
  if (!found_host || !health || !api) {
    return false;
  }
  if (rewrite) {
    health->Set("service", service);
    api->Set("service", service);
    return true;
  }
  const auto* health_service = health->FindString("service");
  const auto* api_service = api->FindString("service");
  return health_service && api_service && *health_service == service &&
         *api_service == service;
}

}  // namespace magican::runtime
