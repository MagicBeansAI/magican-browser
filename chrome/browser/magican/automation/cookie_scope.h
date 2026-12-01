// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_COOKIE_SCOPE_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_COOKIE_SCOPE_H_

#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/values.h"

class GURL;

// Cookie scope B2 (plans/work/out/proposal-C2-cookie-scope.md, approved by
// the user): a scoped session's cookie methods reach only the sites its
// lane's tabs committed while owned. Content's Network and Storage handlers
// otherwise read and write the whole storage partition.
namespace magican::automation {

// The site of a host or cookie domain: its registrable domain (eTLD+1,
// private registries included), or the host itself for IP addresses and
// hosts without one. Lowercase, without a cookie domain's leading dot.
std::string SiteForHost(std::string_view host);

// The site of a committed document URL; std::nullopt for anything but
// http(s), which has no cookies of its own.
std::optional<std::string> SiteForUrl(const GURL& url);

enum class CookieMethodAction {
  // Not a cookie or storage-clearing method: forwarded as usual.
  kNotCookie,
  // A whole-partition read: forwarded, and the reply's cookies outside the
  // lane's sites are dropped (FilterCookies).
  kFilterResult,
  // A write, delete or clear that targets only the lane's sites: forwarded.
  kForward,
  // A well-formed batch write (Network.setCookies, Storage.setCookies):
  // DropCookiesOutside keeps the lane's sites' cookies, and the reply lists
  // the dropped sites (contract v1 §7.1, C1 decision on state load).
  kScopeBatch,
  // Targets a site outside the lane, or no site at all: refused.
  kRefuse,
  // Any other Storage.* method, ServiceWorker.*, BackgroundService.*,
  // FedCm.*, Network.loadNetworkResource and the device-bound session
  // methods: not available to a scoped session at all.
  // Content checks those origins only against the URL policy
  // (storage_handler.cc:618-653), which allows every web origin, and no
  // scoped client uses them (agent-browser sends none).
  kDeny,
};

struct CookieMethodDecision {
  CookieMethodAction action = CookieMethodAction::kNotCookie;
  // Why, for kRefuse.
  std::string reason;
};

// kScopeBatch: removes from `params`' "cookies" every cookie that targets a
// site outside `sites`, and returns those sites, sorted, without repeats.
std::vector<std::string> DropCookiesOutside(base::DictValue& params,
                                            const std::set<std::string>& sites);

// `sites` are the lane's committed sites (LaneRegistry::SitesOf).
CookieMethodDecision ClassifyCookieMethod(std::string_view method,
                                          const base::DictValue& params,
                                          const std::set<std::string>& sites);

// Cookie scope B2 for events. Content puts raw Cookie and Set-Cookie headers
// and full cookie objects into Network and Fetch events for every request
// the tab makes (network_handler.cc:4033-4097), so a page's credentialed
// fetch() to any site would show that site's cookies. On a scoped session:
// the raw-header events (ExtraInfo, early hints, WebSocket handshakes) are
// dropped, since no client reads them; request and response objects whose
// URL is outside `sites` lose their cookie headers (requestWillBeSent,
// responseReceived, signedExchangeReceived, Fetch.requestPaused and
// Fetch.authRequired). Returns false if the
// event must not be sent at all.
bool ScrubCookieEvent(std::string_view method,
                      base::DictValue& params,
                      const std::set<std::string>& sites);

// Fetch.fulfillRequest / Fetch.continueResponse on a scoped session. Content
// stores the given response's Set-Cookie headers for the intercepted
// request's URL (devtools_url_loader_interceptor.cc:1650-1700), so a lane
// could plant another site's cookie that Network.setCookie refuses. For a
// request outside the lane's sites, or one this session never saw paused
// (`request_in_lane` false), Set-Cookie entries are removed;
// binaryResponseHeaders, which carry them opaquely, are refused. kNotCookie
// for every other method.
CookieMethodDecision ScrubResponseOverride(std::string_view method,
                                           base::DictValue& params,
                                           bool request_in_lane);

// What the session saw of a Fetch.authRequired challenge.
struct AuthChallenge {
  std::string url;
  // authChallenge.source == "Proxy".
  bool proxy = false;
};

// Fetch.continueWithAuth on a scoped session. Credentials provided for a
// server's challenge land in the HTTP auth cache for that server, which is
// not partitioned by default (http_auth_controller.cc:396), so a lane could
// plant credentials for any site. ProvideCredentials is allowed for a proxy
// challenge (agent-browser answers those with its proxy credentials,
// actions.rs:978-1012) or a server inside `sites`. Otherwise, including
// for a challenge the session never saw (`challenge` null), the answer is
// rewritten to CancelAuth: refusing it would leave the request paused (the
// client ignores the reply), while cancelling lets the page see the 401.
// Default and CancelAuth always pass. kForward for continueWithAuth,
// kNotCookie for every other method.
CookieMethodDecision CheckAuthResponse(std::string_view method,
                                       base::DictValue& params,
                                       const AuthChallenge* challenge,
                                       const std::set<std::string>& sites);

// Drops the entries of `result`'s "cookies" list whose domain is outside
// `sites`.
void FilterCookies(base::DictValue& result, const std::set<std::string>& sites);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_COOKIE_SCOPE_H_
