// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/cookie_scope.h"

#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/json/json_reader.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::automation {
namespace {

base::DictValue Dict(std::string_view json) {
  std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  EXPECT_TRUE(dict) << json;
  return dict ? std::move(*dict) : base::DictValue();
}

CookieMethodAction Action(std::string_view method,
                          std::string_view params_json,
                          const std::set<std::string>& sites) {
  return ClassifyCookieMethod(method, Dict(params_json), sites).action;
}

// A function, not a global: a namespace-scope std::set has an exit-time
// destructor, which -Wexit-time-destructors rejects.
std::set<std::string> Sites() {
  return {"example.com", "127.0.0.1"};
}

TEST(MagicanCookieScopeTest, SitesAreRegistrableDomains) {
  EXPECT_EQ("example.com", SiteForHost("www.example.com"));
  EXPECT_EQ("example.com", SiteForHost(".Example.COM"));
  EXPECT_EQ("example.co.uk", SiteForHost("a.b.example.co.uk"));
  // Private registries count: one github.io site is not another.
  EXPECT_EQ("alice.github.io", SiteForHost("alice.github.io"));
  EXPECT_EQ("127.0.0.1", SiteForHost("127.0.0.1"));
  EXPECT_EQ("localhost", SiteForHost("localhost"));

  EXPECT_EQ("example.com", SiteForUrl(GURL("https://mail.example.com/x")));
  EXPECT_EQ(std::nullopt, SiteForUrl(GURL("about:blank")));
  EXPECT_EQ(std::nullopt, SiteForUrl(GURL("data:text/html,hi")));
  EXPECT_EQ(std::nullopt, SiteForUrl(GURL("file:///etc/passwd")));
}

TEST(MagicanCookieScopeTest, ReadsAreFiltered) {
  for (const char* method :
       {"Network.getAllCookies", "Network.getCookies", "Storage.getCookies"}) {
    EXPECT_EQ(CookieMethodAction::kFilterResult, Action(method, "{}", Sites()))
        << method;
  }
  EXPECT_EQ(CookieMethodAction::kNotCookie,
            Action("Runtime.evaluate", "{}", Sites()));
}

TEST(MagicanCookieScopeTest, FilterKeepsOnlyTheLanesSites) {
  base::DictValue result =
      Dict(R"({"cookies":[{"name":"a","domain":".example.com"},)"
           R"({"name":"b","domain":"bank.com"},)"
           R"({"name":"c","domain":"app.example.com"},)"
           R"({"name":"d"},)"
           R"({"name":"e","domain":"127.0.0.1"}]})");
  FilterCookies(result, Sites());
  const base::ListValue* cookies = result.FindList("cookies");
  ASSERT_TRUE(cookies);
  std::set<std::string> names;
  for (const base::Value& cookie : *cookies) {
    names.insert(*cookie.GetDict().FindString("name"));
  }
  EXPECT_EQ(std::set<std::string>({"a", "c", "e"}), names);
}

TEST(MagicanCookieScopeTest, WritesMustTargetTheLanesSites) {
  EXPECT_EQ(CookieMethodAction::kForward,
            Action("Network.setCookie",
                   R"({"name":"a","value":"1","url":"https://x.example.com/"})",
                   Sites()));
  EXPECT_EQ(
      CookieMethodAction::kForward,
      Action("Network.setCookie",
             R"({"name":"a","value":"1","domain":".example.com"})", Sites()));
  EXPECT_EQ(
      CookieMethodAction::kRefuse,
      Action("Network.setCookie",
             R"({"name":"a","value":"1","url":"https://bank.com/"})", Sites()));
  // Both named: both must be in scope.
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Network.setCookie",
                   R"({"name":"a","value":"1","url":"https://example.com/",)"
                   R"("domain":"bank.com"})",
                   Sites()));
  EXPECT_EQ(
      CookieMethodAction::kRefuse,
      Action("Network.setCookie", R"({"name":"a","value":"1"})", Sites()));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Network.setCookie",
                   R"({"name":"a","value":"1","url":"not a url"})", Sites()));
}

// Contract v1 §7.1 (C1 decision on state load): a batch keeps the lane's
// sites' cookies and drops the others; only a malformed batch is refused.
TEST(MagicanCookieScopeTest, BulkWritesAreScoped) {
  EXPECT_EQ(CookieMethodAction::kScopeBatch,
            Action("Network.setCookies",
                   R"({"cookies":[{"name":"a","value":"1",)"
                   R"("domain":"example.com"}]})",
                   Sites()));
  EXPECT_EQ(CookieMethodAction::kScopeBatch,
            Action("Storage.setCookies",
                   R"({"cookies":[{"name":"a","value":"1",)"
                   R"("domain":"example.com"},{"name":"b","value":"1",)"
                   R"("domain":"bank.com"}]})",
                   Sites()));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Network.setCookies", R"({"cookies":[7]})", Sites()));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Network.setCookies",
                   R"({"cookies":[{"name":"a","value":"1"}]})", Sites()));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Network.setCookies",
                   R"({"cookies":[{"name":"a","value":"1",)"
                   R"("url":"not a url"}]})",
                   Sites()));
}

TEST(MagicanCookieScopeTest, DropCookiesOutsideListsTheDroppedSites) {
  std::optional<base::DictValue> params = base::JSONReader::ReadDict(
      R"({"cookies":[{"name":"a","domain":"www.example.com"},)"
      R"({"name":"b","domain":"bank.com"},)"
      R"({"name":"c","url":"https://login.bank.com/"},)"
      R"({"name":"d","url":"https://shop.com/"}]})",
      base::JSON_PARSE_RFC);
  ASSERT_TRUE(params);
  EXPECT_EQ(std::vector<std::string>({"bank.com", "shop.com"}),
            DropCookiesOutside(*params, Sites()));
  const base::ListValue* kept = params->FindList("cookies");
  ASSERT_TRUE(kept);
  ASSERT_EQ(1u, kept->size());
  EXPECT_EQ("a", *(*kept)[0].GetDict().FindString("name"));

  // Nothing of the lane's: an empty batch, still forwarded.
  std::optional<base::DictValue> none = base::JSONReader::ReadDict(
      R"({"cookies":[{"name":"b","domain":"bank.com"}]})",
      base::JSON_PARSE_RFC);
  ASSERT_TRUE(none);
  EXPECT_EQ(std::vector<std::string>({"bank.com"}),
            DropCookiesOutside(*none, Sites()));
  EXPECT_TRUE(none->FindList("cookies")->empty());
}

TEST(MagicanCookieScopeTest, DeletesMustNameAScopedSite) {
  EXPECT_EQ(CookieMethodAction::kForward,
            Action("Network.deleteCookies",
                   R"({"name":"a","url":"https://example.com/"})", Sites()));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Network.deleteCookies",
                   R"({"name":"a","domain":"bank.com"})", Sites()));
  // An empty domain would pass content's own check and match widely.
  EXPECT_EQ(
      CookieMethodAction::kRefuse,
      Action("Network.deleteCookies", R"({"name":"a","domain":""})", Sites()));
}

TEST(MagicanCookieScopeTest, ClearingStorageNeedsAScopedOrigin) {
  EXPECT_EQ(CookieMethodAction::kForward,
            Action("Storage.clearDataForOrigin",
                   R"({"origin":"https://www.example.com",)"
                   R"("storageTypes":"cookies"})",
                   Sites()));
  EXPECT_EQ(
      CookieMethodAction::kRefuse,
      Action("Storage.clearDataForOrigin",
             R"({"origin":"https://bank.com","storageTypes":"all"})", Sites()));
  EXPECT_EQ(CookieMethodAction::kForward,
            Action("Storage.clearDataForStorageKey",
                   R"({"storageKey":"https://example.com/^0https://bank.com",)"
                   R"("storageTypes":"all"})",
                   Sites()));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Storage.clearDataForStorageKey",
                   R"({"storageKey":"https://bank.com/","storageTypes":"all"})",
                   Sites()));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Storage.clearDataForOrigin", R"({"storageTypes":"all"})",
                   Sites()));
}

// Other Storage.* methods take any origin; a scoped session gets none.
TEST(MagicanCookieScopeTest, OtherStorageMethodsAreDenied) {
  for (const char* method :
       {"Storage.deleteStorageBucket", "Storage.getSharedStorageEntries",
        "Storage.clearSharedStorageEntries", "Storage.overrideQuotaForOrigin",
        "Storage.getUsageAndQuota", "Storage.clearTrustTokens"}) {
    CookieMethodDecision decision = ClassifyCookieMethod(
        method, Dict(R"({"origin":"https://example.com"})"), Sites());
    EXPECT_EQ(CookieMethodAction::kDeny, decision.action) << method;
    EXPECT_EQ(std::string("method not allowed: ") + method, decision.reason);
  }
  // The cookie ones keep their own handling.
  EXPECT_EQ(CookieMethodAction::kFilterResult,
            Action("Storage.getCookies", "{}", Sites()));
}

// Self round 1 (independent read, C-2): events carry cookies too.
TEST(MagicanCookieScopeTest, RawHeaderEventsAreDropped) {
  for (const char* method : {"Network.requestWillBeSentExtraInfo",
                             "Network.responseReceivedExtraInfo",
                             "Network.responseReceivedEarlyHints",
                             "Network.webSocketWillSendHandshakeRequest",
                             "Network.webSocketHandshakeResponseReceived"}) {
    base::DictValue params = Dict(R"({"requestId":"1"})");
    EXPECT_FALSE(ScrubCookieEvent(method, params, Sites())) << method;
  }
  base::DictValue params = Dict(R"({"timestamp":1})");
  EXPECT_TRUE(ScrubCookieEvent("Page.loadEventFired", params, Sites()));
}

TEST(MagicanCookieScopeTest, OutOfLaneRequestsLoseCookieHeaders) {
  base::DictValue params =
      Dict(R"({"request":{"url":"https://bank.com/api",)"
           R"("headers":{"Cookie":"s=1","Accept":"*/*"}},)"
           R"("redirectResponse":{"url":"https://bank.com/old",)"
           R"("headers":{"set-cookie":"s=2","Location":"/api"},)"
           R"("headersText":"HTTP/1.1 302\r\nSet-Cookie: s=2"}})");
  EXPECT_TRUE(ScrubCookieEvent("Network.requestWillBeSent", params, Sites()));
  EXPECT_FALSE(params.FindStringByDottedPath("request.headers.Cookie"));
  EXPECT_TRUE(params.FindStringByDottedPath("request.headers.Accept"));
  EXPECT_FALSE(
      params.FindStringByDottedPath("redirectResponse.headers.set-cookie"));
  EXPECT_TRUE(
      params.FindStringByDottedPath("redirectResponse.headers.Location"));
  EXPECT_FALSE(params.FindStringByDottedPath("redirectResponse.headersText"));
}

TEST(MagicanCookieScopeTest, InLaneRequestsKeepCookieHeaders) {
  base::DictValue params =
      Dict(R"({"response":{"url":"https://app.example.com/",)"
           R"("headers":{"Set-Cookie":"s=1"}}})");
  EXPECT_TRUE(ScrubCookieEvent("Network.responseReceived", params, Sites()));
  EXPECT_TRUE(params.FindStringByDottedPath("response.headers.Set-Cookie"));

  params = Dict(R"({"response":{"url":"https://bank.com/",)"
                R"("headers":{"Set-Cookie":"s=1"},)"
                R"("requestHeaders":{"cookie":"s=0"}}})");
  EXPECT_TRUE(ScrubCookieEvent("Network.responseReceived", params, Sites()));
  EXPECT_FALSE(params.FindStringByDottedPath("response.headers.Set-Cookie"));
  EXPECT_FALSE(params.FindStringByDottedPath("response.requestHeaders.cookie"));
}

TEST(MagicanCookieScopeTest, PausedOutOfLaneResponsesLoseSetCookie) {
  base::DictValue params = Dict(
      R"({"request":{"url":"https://bank.com/","headers":{"Cookie":"s=1"}},)"
      R"("responseHeaders":[{"name":"Set-Cookie","value":"s=2"},)"
      R"({"name":"Content-Type","value":"text/html"}]})");
  EXPECT_TRUE(ScrubCookieEvent("Fetch.requestPaused", params, Sites()));
  EXPECT_FALSE(params.FindStringByDottedPath("request.headers.Cookie"));
  const base::ListValue* headers = params.FindList("responseHeaders");
  ASSERT_EQ(1u, headers->size());
  EXPECT_EQ("Content-Type", *(*headers)[0].GetDict().FindString("name"));
}

// Self round 2 (independent read, C-1).
TEST(MagicanCookieScopeTest, AuthChallengesAndExchangesAreScrubbed) {
  base::DictValue params = Dict(
      R"({"requestId":"1","request":{"url":"https://bank.com/api",)"
      R"("headers":{"Cookie":"s=1","Accept":"*/*"}},)"
      R"("authChallenge":{"origin":"https://bank.com","scheme":"basic"}})");
  EXPECT_TRUE(ScrubCookieEvent("Fetch.authRequired", params, Sites()));
  EXPECT_FALSE(params.FindStringByDottedPath("request.headers.Cookie"));
  EXPECT_TRUE(params.FindStringByDottedPath("request.headers.Accept"));

  params = Dict(R"({"requestId":"2","info":{"outerResponse":{)"
                R"("url":"https://bank.com/sxg","headers":)"
                R"({"Set-Cookie":"s=2"}}}})");
  EXPECT_TRUE(
      ScrubCookieEvent("Network.signedExchangeReceived", params, Sites()));
  EXPECT_FALSE(
      params.FindStringByDottedPath("info.outerResponse.headers.Set-Cookie"));
}

// Self round 2 (independent read, C-2, I-2): other routes to every site.
TEST(MagicanCookieScopeTest, CrossSiteLoadsAndWorkersAreDenied) {
  for (const char* method :
       {"Network.loadNetworkResource", "Network.enableDeviceBoundSessions",
        "Network.deleteDeviceBoundSession", "ServiceWorker.enable",
        "ServiceWorker.unregister", "ServiceWorker.deliverPushMessage",
        "BackgroundService.startObserving", "FedCm.enable",
        "FedCm.selectAccount", "Debugger.evaluateOnCallFrame",
        "HeapProfiler.takeHeapSnapshot", "Profiler.enable", "Profiler.start",
        "Profiler.takePreciseCoverage", "Memory.simulatePressureNotification",
        "DOMDebugger.getEventListeners", "Runtime.compileScript",
        "Runtime.runScript", "Runtime.globalLexicalScopeNames"}) {
    CookieMethodDecision decision =
        ClassifyCookieMethod(method, Dict("{}"), Sites());
    EXPECT_EQ(CookieMethodAction::kDeny, decision.action) << method;
  }
  EXPECT_EQ(CookieMethodAction::kNotCookie,
            Action("Network.enable", "{}", Sites()));
}

// Self round 2 (independent read, I-1): no cookie planting through Fetch.
TEST(MagicanCookieScopeTest, OutOfLaneResponseOverridesLoseSetCookie) {
  base::DictValue params =
      Dict(R"({"requestId":"1","responseCode":200,"responseHeaders":[)"
           R"({"name":"set-cookie","value":"s=evil; Domain=bank.com"},)"
           R"({"name":"Content-Type","value":"text/html"}]})");
  CookieMethodDecision decision = ScrubResponseOverride(
      "Fetch.fulfillRequest", params, /*request_in_lane=*/false);
  EXPECT_EQ(CookieMethodAction::kForward, decision.action);
  ASSERT_EQ(1u, params.FindList("responseHeaders")->size());

  params = Dict(R"({"requestId":"1","responseHeaders":[)"
                R"({"name":"Set-Cookie","value":"s=1"}]})");
  EXPECT_EQ(CookieMethodAction::kForward,
            ScrubResponseOverride("Fetch.continueResponse", params,
                                  /*request_in_lane=*/true)
                .action);
  EXPECT_EQ(1u, params.FindList("responseHeaders")->size());

  params = Dict(R"({"requestId":"1","binaryResponseHeaders":"AAAA"})");
  EXPECT_EQ(CookieMethodAction::kRefuse,
            ScrubResponseOverride("Fetch.fulfillRequest", params,
                                  /*request_in_lane=*/false)
                .action);
  EXPECT_EQ(
      CookieMethodAction::kNotCookie,
      ScrubResponseOverride("Fetch.continueRequest", params, false).action);
}

// Self round 3 (independent sweep, I-2): no planting HTTP-auth credentials
// for other sites.
TEST(MagicanCookieScopeTest, AuthCredentialsOnlyForProxiesAndLaneServers) {
  const AuthChallenge proxy{"https://bank.com/", /*proxy=*/true};
  const AuthChallenge lane_server{"https://intranet.example.com/", false};
  const AuthChallenge other_server{"https://bank.com/", false};
  // The response sent on: credentials kept, or rewritten to CancelAuth.
  auto sent = [&](const AuthChallenge* challenge) {
    base::DictValue params = Dict(
        R"({"requestId":"1","authChallengeResponse":{)"
        R"("response":"ProvideCredentials","username":"u","password":"p"}})");
    EXPECT_EQ(
        CookieMethodAction::kForward,
        CheckAuthResponse("Fetch.continueWithAuth", params, challenge, Sites())
            .action);
    EXPECT_EQ(params.FindStringByDottedPath("authChallengeResponse.response")
                      ->compare("CancelAuth") == 0,
              !params.FindStringByDottedPath("authChallengeResponse.password"));
    return *params.FindStringByDottedPath("authChallengeResponse.response");
  };
  EXPECT_EQ("ProvideCredentials", sent(&proxy));
  EXPECT_EQ("ProvideCredentials", sent(&lane_server));
  EXPECT_EQ("CancelAuth", sent(&other_server));
  EXPECT_EQ("CancelAuth", sent(nullptr));

  base::DictValue cancel = Dict(
      R"({"requestId":"1","authChallengeResponse":{"response":"CancelAuth"}})");
  EXPECT_EQ(
      CookieMethodAction::kForward,
      CheckAuthResponse("Fetch.continueWithAuth", cancel, nullptr, Sites())
          .action);
  EXPECT_EQ(CookieMethodAction::kNotCookie,
            CheckAuthResponse("Fetch.continueRequest", cancel, nullptr, Sites())
                .action);
}

TEST(MagicanCookieScopeTest, EmptyLaneReachesNothing) {
  EXPECT_EQ(
      CookieMethodAction::kRefuse,
      Action("Network.setCookie",
             R"({"name":"a","value":"1","url":"https://example.com/"})", {}));
  base::DictValue result =
      Dict(R"({"cookies":[{"name":"a","domain":"example.com"}]})");
  FilterCookies(result, {});
  EXPECT_TRUE(result.FindList("cookies")->empty());
}

}  // namespace
}  // namespace magican::automation
