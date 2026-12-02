// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/cookie_scope.h"

#include <vector>

#include "base/containers/fixed_flat_set.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "url/gurl.h"

namespace magican::automation {

namespace {

// Whole-partition reads (network_handler.cc:2359-2413,
// storage_handler.cc:435-462).
constexpr auto kCookieReads = base::MakeFixedFlatSet<std::string_view>({
    "Network.getAllCookies",
    "Network.getCookies",
    "Storage.getCookies",
});

// Events that exist to carry raw headers and cookie objects. No scoped
// client reads them (agent-browser, the trace capture and MagicVault use
// Network.requestWillBeSent and responseReceived).
constexpr auto kRawHeaderEvents = base::MakeFixedFlatSet<std::string_view>({
    "Network.requestWillBeSentExtraInfo",
    "Network.responseReceivedEarlyHints",
    "Network.responseReceivedExtraInfo",
    "Network.webSocketHandshakeResponseReceived",
    "Network.webSocketWillSendHandshakeRequest",
});

bool IsCookieHeader(std::string_view name) {
  return base::EqualsCaseInsensitiveASCII(name, "cookie") ||
         base::EqualsCaseInsensitiveASCII(name, "cookie2") ||
         base::EqualsCaseInsensitiveASCII(name, "set-cookie") ||
         base::EqualsCaseInsensitiveASCII(name, "set-cookie2");
}

bool OutsideSites(const std::string* url, const std::set<std::string>& sites) {
  if (!url) {
    return true;
  }
  std::optional<std::string> site = SiteForUrl(GURL(*url));
  return !site || !sites.contains(*site);
}

// Network.Headers: an object of name -> value.
void StripCookieHeaders(base::DictValue* headers) {
  if (!headers) {
    return;
  }
  std::vector<std::string> names;
  for (const auto [name, value] : *headers) {
    if (IsCookieHeader(name)) {
      names.push_back(name);
    }
  }
  for (const std::string& name : names) {
    headers->Remove(name);
  }
}

// A Network.Response for a URL outside the lane's sites.
void ScrubResponse(base::DictValue* response,
                   const std::set<std::string>& sites) {
  if (!response || !OutsideSites(response->FindString("url"), sites)) {
    return;
  }
  StripCookieHeaders(response->FindDict("headers"));
  StripCookieHeaders(response->FindDict("requestHeaders"));
  response->Remove("headersText");
  response->Remove("requestHeadersText");
}

CookieMethodDecision Refuse(std::string reason) {
  return {CookieMethodAction::kRefuse, std::move(reason)};
}

// The sites a cookie parameter (Network.CookieParam, or deleteCookies'
// params) targets: its domain and its url's host. Empty if it names neither.
// Content refuses that only when both are absent
// (network_handler.cc:2577-2579); an empty domain string passes its check,
// so an empty string counts as absent here.
std::optional<std::vector<std::string>> TargetSites(
    const base::DictValue& cookie) {
  std::vector<std::string> targets;
  if (const std::string* domain = cookie.FindString("domain");
      domain && !domain->empty()) {
    targets.push_back(SiteForHost(*domain));
  }
  if (const std::string* url = cookie.FindString("url"); url && !url->empty()) {
    const GURL gurl(*url);
    if (!gurl.is_valid() || !gurl.has_host()) {
      return std::nullopt;
    }
    targets.push_back(SiteForHost(gurl.host()));
  }
  return targets;
}

// kForward if `cookie` targets only sites in `sites`.
CookieMethodDecision CheckCookieTarget(const base::DictValue& cookie,
                                       std::string_view method,
                                       const std::set<std::string>& sites) {
  std::optional<std::vector<std::string>> targets = TargetSites(cookie);
  if (!targets) {
    return Refuse(base::StrCat({method, ": invalid cookie url"}));
  }
  if (targets->empty()) {
    return Refuse(base::StrCat(
        {method, ": a scoped session must name the cookie's url or domain"}));
  }
  for (const std::string& site : *targets) {
    if (!sites.contains(site)) {
      // The site is not named: error messages never echo params (contract
      // v1 §2).
      return Refuse(base::StrCat(
          {method, ": a cookie is outside this execution's sites"}));
    }
  }
  return {CookieMethodAction::kForward, {}};
}

// Storage.clearDataForOrigin / clearDataForStorageKey: the origin whose data
// would be cleared. A serialized storage key starts with its origin; any
// top-level-site part follows a '^' (blink::StorageKey::Serialize).
CookieMethodDecision CheckOrigin(std::string_view method,
                                 std::string_view origin_or_key,
                                 const std::set<std::string>& sites) {
  const size_t caret = origin_or_key.find('^');
  const GURL origin(origin_or_key.substr(0, caret));
  if (!origin.is_valid() || !origin.has_host()) {
    return Refuse(base::StrCat({method, ": invalid origin"}));
  }
  const std::string site = SiteForHost(origin.host());
  if (!sites.contains(site)) {
    return Refuse(base::StrCat(
        {method, ": the origin is outside this execution's sites"}));
  }
  return {CookieMethodAction::kForward, {}};
}

}  // namespace

std::string SiteForHost(std::string_view host) {
  if (base::StartsWith(host, ".")) {
    host.remove_prefix(1);
  }
  const std::string lower = base::ToLowerASCII(host);
  std::string site = net::registry_controlled_domains::GetDomainAndRegistry(
      lower, net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES);
  return site.empty() ? lower : site;
}

std::optional<std::string> SiteForUrl(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || !url.has_host()) {
    return std::nullopt;
  }
  return SiteForHost(url.host());
}

std::vector<std::string> DropCookiesOutside(
    base::DictValue& params,
    const std::set<std::string>& sites) {
  std::set<std::string> dropped;
  if (base::ListValue* cookies = params.FindList("cookies")) {
    cookies->EraseIf([&](const base::Value& cookie) {
      std::optional<std::vector<std::string>> targets =
          cookie.is_dict() ? TargetSites(cookie.GetDict()) : std::nullopt;
      // ClassifyCookieMethod refused anything malformed; drop it anyway.
      if (!targets || targets->empty()) {
        return true;
      }
      bool outside = false;
      for (const std::string& site : *targets) {
        if (!sites.contains(site)) {
          dropped.insert(site);
          outside = true;
        }
      }
      return outside;
    });
  }
  return std::vector<std::string>(dropped.begin(), dropped.end());
}

CookieMethodDecision ClassifyCookieMethod(std::string_view method,
                                          const base::DictValue& params,
                                          const std::set<std::string>& sites) {
  if (kCookieReads.contains(method)) {
    return {CookieMethodAction::kFilterResult, {}};
  }
  if (method == "Network.setCookie" || method == "Network.deleteCookies") {
    return CheckCookieTarget(params, method, sites);
  }
  if (method == "Network.setCookies" || method == "Storage.setCookies") {
    const base::ListValue* cookies = params.FindList("cookies");
    if (!cookies) {
      // Content refuses it too; nothing to scope.
      return {CookieMethodAction::kForward, {}};
    }
    // A malformed cookie, or one naming no site, still refuses the batch;
    // cookies of other sites are dropped (contract v1 §7.1).
    for (const base::Value& cookie : *cookies) {
      if (!cookie.is_dict()) {
        return Refuse(base::StrCat({method, ": invalid cookie"}));
      }
      std::optional<std::vector<std::string>> targets =
          TargetSites(cookie.GetDict());
      if (!targets) {
        return Refuse(base::StrCat({method, ": invalid cookie url"}));
      }
      if (targets->empty()) {
        return Refuse(base::StrCat(
            {method,
             ": a scoped session must name the cookie's url or domain"}));
      }
    }
    return {CookieMethodAction::kScopeBatch, {}};
  }
  if (method == "Storage.clearDataForOrigin") {
    const std::string* origin = params.FindString("origin");
    return CheckOrigin(method, origin ? *origin : std::string_view(), sites);
  }
  if (method == "Storage.clearDataForStorageKey") {
    const std::string* key = params.FindString("storageKey");
    return CheckOrigin(method, key ? *key : std::string_view(), sites);
  }
  // Storage buckets, shared storage, quota overrides, trust tokens and
  // interest groups of any origin: deleteStorageBucket alone would wipe
  // another site's data.
  if (base::StartsWith(method, "Storage.")) {
    return {CookieMethodAction::kDeny,
            base::StrCat({"method not allowed: ", method})};
  }
  // A credentialed load of any URL from the tab's frame, whose reply holds
  // every response header, Set-Cookie included, and the body without CORS
  // (network_handler.cc:4136-4139, 4194-4220).
  if (method == "Network.loadNetworkResource") {
    return {CookieMethodAction::kDeny,
            base::StrCat({"method not allowed: ", method})};
  }
  // Device-bound sessions of every site: enableDeviceBoundSessions streams
  // their events, session ids included, and deleteDeviceBoundSession ends
  // any site's session, logging the user out (network_handler.cc:2135-2139,
  // 2222-2274).
  // Runtime.compileScript {persistScript} binds a script to the named
  // context, and runScript later runs it there without naming any; neither
  // can be pinned to a uniqueContextId, and content queues them across a
  // cross-document navigation (devtools_session.cc:244-265), so a stale
  // context id could reach an extension world in the new renderer.
  // globalLexicalScopeNames reads a context's top-level names. No scoped
  // client uses them (WorldGuard, world_guard.h).
  if (method == "Runtime.compileScript" || method == "Runtime.runScript" ||
      method == "Runtime.globalLexicalScopeNames") {
    return {CookieMethodAction::kDeny,
            base::StrCat({"method not allowed: ", method})};
  }
  if (method == "Network.enableDeviceBoundSessions" ||
      method == "Network.deleteDeviceBoundSession") {
    return {CookieMethodAction::kDeny,
            base::StrCat({"method not allowed: ", method})};
  }
  // Every site's service workers and background-service records:
  // ServiceWorker.enable lists all registrations and unregister or
  // deliverPushMessage take any origin (service_worker_handler.cc:285-327).
  // FedCm.* has no trust check: dialogShown reveals every account the
  // identity provider knows, fetched with its cookies, and selectAccount
  // signs the user in without a click (fedcm_handler.cc:92-192).
  // Debugger.* evaluates on call frames of any world (extension worlds
  // included), HeapProfiler.* snapshots every world's heap, and
  // Memory.simulatePressureNotification raises browser-wide memory pressure
  // (memory_handler.cc:93-108). No scoped client uses them.
  if (base::StartsWith(method, "ServiceWorker.") ||
      base::StartsWith(method, "BackgroundService.") ||
      base::StartsWith(method, "FedCm.") ||
      base::StartsWith(method, "Debugger.") ||
      base::StartsWith(method, "HeapProfiler.") ||
      // Profiler.* reports every script of the page's process, extension
      // content scripts' URLs included (C1, 1 Dec 21:15). agent-browser's
      // profiler uses Tracing, not this domain.
      base::StartsWith(method, "Profiler.") ||
      base::StartsWith(method, "Memory.") ||
      // DOMDebugger.getEventListeners {pierce:true} returns content
      // scripts' listener functions under a main-world object id
      // (inspector_dom_debugger_agent.cc:118-122, 446-457).
      base::StartsWith(method, "DOMDebugger.")) {
    return {CookieMethodAction::kDeny,
            base::StrCat({"method not allowed: ", method})};
  }
  return {};
}

bool ScrubCookieEvent(std::string_view method,
                      base::DictValue& params,
                      const std::set<std::string>& sites) {
  if (kRawHeaderEvents.contains(method)) {
    return false;
  }
  if (method == "Network.requestWillBeSent") {
    if (base::DictValue* request = params.FindDict("request");
        request && OutsideSites(request->FindString("url"), sites)) {
      StripCookieHeaders(request->FindDict("headers"));
    }
    ScrubResponse(params.FindDict("redirectResponse"), sites);
  } else if (method == "Network.responseReceived") {
    ScrubResponse(params.FindDict("response"), sites);
  } else if (method == "Network.signedExchangeReceived") {
    if (base::DictValue* info = params.FindDict("info")) {
      ScrubResponse(info->FindDict("outerResponse"), sites);
    }
  } else if (method == "Fetch.authRequired") {
    // Carries the request's full Cookie line, HttpOnly cookies included
    // (devtools_url_loader_interceptor.cc:2318-2321).
    if (base::DictValue* request = params.FindDict("request");
        request && OutsideSites(request->FindString("url"), sites)) {
      StripCookieHeaders(request->FindDict("headers"));
    }
  } else if (method == "Fetch.requestPaused") {
    base::DictValue* request = params.FindDict("request");
    if (OutsideSites(request ? request->FindString("url") : nullptr, sites)) {
      if (request) {
        StripCookieHeaders(request->FindDict("headers"));
      }
      // Fetch.HeaderEntry list: [{name, value}].
      if (base::ListValue* headers = params.FindList("responseHeaders")) {
        headers->EraseIf([](const base::Value& entry) {
          const std::string* name =
              entry.is_dict() ? entry.GetDict().FindString("name") : nullptr;
          return name && IsCookieHeader(*name);
        });
      }
    }
  }
  return true;
}

CookieMethodDecision ScrubResponseOverride(std::string_view method,
                                           base::DictValue& params,
                                           bool request_in_lane) {
  if (method != "Fetch.fulfillRequest" && method != "Fetch.continueResponse") {
    return {};
  }
  if (request_in_lane) {
    return {CookieMethodAction::kForward, {}};
  }
  if (params.contains("binaryResponseHeaders")) {
    return Refuse(base::StrCat(
        {method,
         ": binaryResponseHeaders are not allowed for a request outside "
         "this execution's sites"}));
  }
  if (base::ListValue* headers = params.FindList("responseHeaders")) {
    headers->EraseIf([](const base::Value& entry) {
      const std::string* name =
          entry.is_dict() ? entry.GetDict().FindString("name") : nullptr;
      return name && IsCookieHeader(*name);
    });
  }
  return {CookieMethodAction::kForward, {}};
}

CookieMethodDecision CheckAuthResponse(std::string_view method,
                                       base::DictValue& params,
                                       const AuthChallenge* challenge,
                                       const std::set<std::string>& sites) {
  if (method != "Fetch.continueWithAuth") {
    return {};
  }
  const std::string* response =
      params.FindStringByDottedPath("authChallengeResponse.response");
  if (!response || *response != "ProvideCredentials") {
    return {CookieMethodAction::kForward, {}};
  }
  if (challenge &&
      (challenge->proxy || !OutsideSites(&challenge->url, sites))) {
    return {CookieMethodAction::kForward, {}};
  }
  base::DictValue cancel;
  cancel.Set("response", "CancelAuth");
  params.Set("authChallengeResponse", std::move(cancel));
  return {CookieMethodAction::kForward, {}};
}

void FilterCookies(base::DictValue& result,
                   const std::set<std::string>& sites) {
  base::ListValue* cookies = result.FindList("cookies");
  if (!cookies) {
    return;
  }
  cookies->EraseIf([&sites](const base::Value& cookie) {
    const std::string* domain =
        cookie.is_dict() ? cookie.GetDict().FindString("domain") : nullptr;
    return !domain || !sites.contains(SiteForHost(*domain));
  });
}

}  // namespace magican::automation
