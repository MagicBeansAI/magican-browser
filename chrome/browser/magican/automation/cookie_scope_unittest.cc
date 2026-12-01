// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/cookie_scope.h"

#include <optional>
#include <set>
#include <string>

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

const std::set<std::string> kSites = {"example.com", "127.0.0.1"};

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
    EXPECT_EQ(CookieMethodAction::kFilterResult, Action(method, "{}", kSites))
        << method;
  }
  EXPECT_EQ(CookieMethodAction::kNotCookie,
            Action("Runtime.evaluate", "{}", kSites));
}

TEST(MagicanCookieScopeTest, FilterKeepsOnlyTheLanesSites) {
  base::DictValue result = Dict(
      R"({"cookies":[{"name":"a","domain":".example.com"},)"
      R"({"name":"b","domain":"bank.com"},)"
      R"({"name":"c","domain":"app.example.com"},)"
      R"({"name":"d"},)"
      R"({"name":"e","domain":"127.0.0.1"}]})");
  FilterCookies(result, kSites);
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
                   kSites));
  EXPECT_EQ(CookieMethodAction::kForward,
            Action("Network.setCookie",
                   R"({"name":"a","value":"1","domain":".example.com"})",
                   kSites));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Network.setCookie",
                   R"({"name":"a","value":"1","url":"https://bank.com/"})",
                   kSites));
  // Both named: both must be in scope.
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Network.setCookie",
                   R"({"name":"a","value":"1","url":"https://example.com/",)"
                   R"("domain":"bank.com"})",
                   kSites));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Network.setCookie", R"({"name":"a","value":"1"})", kSites));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Network.setCookie",
                   R"({"name":"a","value":"1","url":"not a url"})", kSites));
}

TEST(MagicanCookieScopeTest, BulkWritesRefuseIfAnyCookieIsOutside) {
  EXPECT_EQ(CookieMethodAction::kForward,
            Action("Network.setCookies",
                   R"({"cookies":[{"name":"a","value":"1",)"
                   R"("domain":"example.com"}]})",
                   kSites));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Storage.setCookies",
                   R"({"cookies":[{"name":"a","value":"1",)"
                   R"("domain":"example.com"},{"name":"b","value":"1",)"
                   R"("domain":"bank.com"}]})",
                   kSites));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Network.setCookies", R"({"cookies":[7]})", kSites));
}

TEST(MagicanCookieScopeTest, DeletesMustNameAScopedSite) {
  EXPECT_EQ(CookieMethodAction::kForward,
            Action("Network.deleteCookies",
                   R"({"name":"a","url":"https://example.com/"})", kSites));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Network.deleteCookies",
                   R"({"name":"a","domain":"bank.com"})", kSites));
  // An empty domain would pass content's own check and match widely.
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Network.deleteCookies", R"({"name":"a","domain":""})",
                   kSites));
}

TEST(MagicanCookieScopeTest, ClearingStorageNeedsAScopedOrigin) {
  EXPECT_EQ(CookieMethodAction::kForward,
            Action("Storage.clearDataForOrigin",
                   R"({"origin":"https://www.example.com",)"
                   R"("storageTypes":"cookies"})",
                   kSites));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Storage.clearDataForOrigin",
                   R"({"origin":"https://bank.com","storageTypes":"all"})",
                   kSites));
  EXPECT_EQ(CookieMethodAction::kForward,
            Action("Storage.clearDataForStorageKey",
                   R"({"storageKey":"https://example.com/^0https://bank.com",)"
                   R"("storageTypes":"all"})",
                   kSites));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Storage.clearDataForStorageKey",
                   R"({"storageKey":"https://bank.com/","storageTypes":"all"})",
                   kSites));
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Storage.clearDataForOrigin", R"({"storageTypes":"all"})",
                   kSites));
}

// Other Storage.* methods take any origin; a scoped session gets none.
TEST(MagicanCookieScopeTest, OtherStorageMethodsAreDenied) {
  for (const char* method :
       {"Storage.deleteStorageBucket", "Storage.getSharedStorageEntries",
        "Storage.clearSharedStorageEntries", "Storage.overrideQuotaForOrigin",
        "Storage.getUsageAndQuota", "Storage.clearTrustTokens"}) {
    CookieMethodDecision decision = ClassifyCookieMethod(
        method, Dict(R"({"origin":"https://example.com"})"), kSites);
    EXPECT_EQ(CookieMethodAction::kDeny, decision.action) << method;
    EXPECT_EQ(std::string("method not allowed: ") + method, decision.reason);
  }
  // The cookie ones keep their own handling.
  EXPECT_EQ(CookieMethodAction::kFilterResult,
            Action("Storage.getCookies", "{}", kSites));
}

TEST(MagicanCookieScopeTest, EmptyLaneReachesNothing) {
  EXPECT_EQ(CookieMethodAction::kRefuse,
            Action("Network.setCookie",
                   R"({"name":"a","value":"1","url":"https://example.com/"})",
                   {}));
  base::DictValue result =
      Dict(R"({"cookies":[{"name":"a","domain":"example.com"}]})");
  FilterCookies(result, {});
  EXPECT_TRUE(result.FindList("cookies")->empty());
}

}  // namespace
}  // namespace magican::automation
