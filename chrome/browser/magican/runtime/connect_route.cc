// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/connect_route.h"

#include <algorithm>
#include <array>
#include <limits>
#include <string_view>
#include <utility>

#include "base/base64.h"
#include "base/base64url.h"
#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/memory/raw_ptr.h"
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
constexpr std::string_view kGoogleCallbackPath = "^/oauth/google/callback$";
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
         url.path() == "/";
}

enum class IngressHostMatch { kNone, kExact, kPossible };

IngressHostMatch MatchIngressHost(const std::string* name,
                                  std::string_view host) {
  if (!name || name->empty() || *name == "*") {
    return IngressHostMatch::kPossible;
  }
  if (*name == host) {
    return IngressHostMatch::kExact;
  }
  const bool wildcard = name->starts_with("*.");
  const auto suffix = std::string_view(*name).substr(wildcard ? 2 : 0);
  // Cloudflared also checks a punycode form. Treat aliases and unrecognized
  // patterns as possible shadows, but edit only the exact managed hostname.
  const GURL canonical(base::StrCat({"https://", suffix}));
  if (!IsPlainOrigin(canonical) || canonical.has_port()) {
    return IngressHostMatch::kPossible;
  }
  auto canonical_host = canonical.host();
  if (canonical_host.ends_with('.')) {
    canonical_host.remove_suffix(1);
  }
  if (!ValidHostname(canonical_host)) {
    return IngressHostMatch::kPossible;
  }
  const bool matches = wildcard
                           ? host.ends_with(base::StrCat({".", canonical_host}))
                           : host == canonical_host;
  return matches ? IngressHostMatch::kPossible : IngressHostMatch::kNone;
}

// Recognize regexes limited to one literal first path segment. In every
// other case the rule might match a managed path, even a single deep suffix.
std::string_view LiteralIngressRoot(const std::string* path) {
  if (!path || !path->starts_with("^/")) {
    return {};
  }
  const std::string_view body = std::string_view(*path).substr(2);
  const auto literal_char = [](char c) {
    return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_';
  };
  const auto root_len = static_cast<size_t>(
      std::ranges::find_if_not(body, literal_char) - body.begin());
  if (root_len == 0) {
    return {};
  }
  const auto tail = body.substr(root_len);
  const bool literal_path =
      tail.starts_with('/') && tail.ends_with('$') &&
      std::ranges::all_of(tail.substr(0, tail.size() - 1), [&](char c) {
        return c == '/' || literal_char(c);
      });
  if (tail == "$" || tail == "/?$" || tail == "(/.*)?$" || tail == "/.*$" ||
      literal_path) {
    return body.substr(0, root_len);
  }
  return {};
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
         (url.host() == "localhost" || url.host() == "127.0.0.1") &&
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
  auto host = url.host();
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
  result.host = base::ToLowerASCII(result.host);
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
  if (!edit.has_value()) {
    return base::unexpected(edit.error());
  }
  result.commit = std::move(edit).value();
  return result;
}

bool HasConnectGoogleCallback(const base::ListValue& ingress,
                              std::string_view host) {
  return std::ranges::any_of(ingress, [&](const base::Value& value) {
    const auto* row = value.GetIfDict();
    if (!row) {
      return false;
    }
    const auto* hostname = row->FindString("hostname");
    const auto* path = row->FindString("path");
    return hostname && *hostname == host && path && *path == kGoogleCallbackPath;
  });
}

bool ConfigureConnectIngress(base::ListValue& ingress,
                             std::string_view host,
                             std::string_view service,
                             bool rewrite,
                             bool require_google_callback) {
  struct ManagedRule {
    std::string_view path;
    std::string_view first_segment;
    raw_ptr<base::DictValue> rule = nullptr;
  };
  // Older tunnels have no Google callback rule. The switch must not add one.
  const bool manages_google_callback = HasConnectGoogleCallback(ingress, host);
  if (require_google_callback && !manages_google_callback) {
    return false;
  }
  auto managed = std::to_array<ManagedRule>({
      {kHostPath, "host"},
      {kHealthPath, "health"},
      {kApiPath, "api"},
      {kGoogleCallbackPath, "oauth"},
  });
  for (auto& value : ingress) {
    auto* rule = value.GetIfDict();
    if (!rule) {
      return false;
    }
    const auto match = MatchIngressHost(rule->FindString("hostname"), host);
    if (match == IngressHostMatch::kNone) {
      continue;
    }
    const auto* path = rule->FindString("path");
    if (match == IngressHostMatch::kExact && path) {
      auto found =
          std::ranges::find(managed, std::string_view(*path), &ManagedRule::path);
      if (found != managed.end()) {
        if (found->rule) {
          return false;
        }
        found->rule = rule;
        continue;
      }
    }
    // Cloudflared takes the first matching rule. A broad or overlapping
    // rule only shadows managed paths that have not been claimed yet.
    const auto root = LiteralIngressRoot(path);
    if (std::ranges::any_of(managed, [&](const ManagedRule& entry) {
          const bool is_managed =
              entry.path != kGoogleCallbackPath || manages_google_callback;
          return is_managed && !entry.rule &&
                 (root.empty() || root == entry.first_segment);
        })) {
      return false;
    }
  }
  auto* host_rule = managed[0].rule.get();
  auto* health = managed[1].rule.get();
  auto* api = managed[2].rule.get();
  auto* google_callback = managed[3].rule.get();
  if (!host_rule || !health || !api ||
      (manages_google_callback && !google_callback) ||
      !BrowserHostService(host_rule->FindString("service"))) {
    return false;
  }
  if (rewrite) {
    health->Set("service", service);
    api->Set("service", service);
    if (google_callback) {
      google_callback->Set("service", service);
    }
    return true;
  }
  const auto matches_service = [service](const base::DictValue& rule) {
    const auto* target = rule.FindString("service");
    return target && *target == service;
  };
  return matches_service(*health) && matches_service(*api) &&
         (!google_callback || matches_service(*google_callback));
}

}  // namespace magican::runtime
