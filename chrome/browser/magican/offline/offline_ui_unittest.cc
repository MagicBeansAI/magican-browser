// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/offline/offline_ui.h"

#include <string>

#include "net/base/net_errors.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::offline {

TEST(OfflineUiTest, SanitizesValidRelativeTargetsOnly) {
  EXPECT_EQ(SanitizeOfflineTargetPath("/feed"), "/feed");
  EXPECT_EQ(SanitizeOfflineTargetPath(" /thread?thread=abc#tab=2 "),
            "/thread?thread=abc");
  EXPECT_EQ(SanitizeOfflineTargetPath("/loom?search=ops"), "/loom?search=ops");

  EXPECT_FALSE(SanitizeOfflineTargetPath(""));
  EXPECT_FALSE(SanitizeOfflineTargetPath("feed"));
  EXPECT_FALSE(SanitizeOfflineTargetPath("//evil.example/feed"));
  EXPECT_FALSE(SanitizeOfflineTargetPath("https://evil.example/feed"));
  EXPECT_FALSE(SanitizeOfflineTargetPath("/\\evil.example"));
  EXPECT_FALSE(SanitizeOfflineTargetPath("/feed\ninjection"));
}

TEST(OfflineUiTest, ResolvesTargetOntoValidatedOriginWithFeedDefault) {
  EXPECT_EQ(ResolveOfflineTargetUrl(GURL("http://localhost:5173"), "/loom"),
            GURL("http://localhost:5173/loom"));
  EXPECT_EQ(ResolveOfflineTargetUrl(GURL("http://127.0.0.1:3002"), ""),
            GURL("http://127.0.0.1:3002/feed"));
  EXPECT_EQ(
      ResolveOfflineTargetUrl(GURL("https://evil.example"), "//evil.example"),
      GURL("http://127.0.0.1:3002/feed"));
}

TEST(OfflineUiTest, BuildsOfflineUrlAndEscapesTarget) {
  EXPECT_EQ(BuildOfflinePageUrl("/feed?x=1"),
            GURL("chrome://magican-offline/?target=%2Ffeed%3Fx%3D1"));
  EXPECT_EQ(BuildOfflinePageUrl("//evil.example"), GURL(kOfflineUrl));
}

TEST(OfflineUiTest, InterceptsOnlyConnectionErrorsOnValidatedUiOrigin) {
  const GURL ui_origin("http://127.0.0.1:3002");
  EXPECT_TRUE(ShouldInterceptFailedNavigation(
      ui_origin, GURL("http://127.0.0.1:3002/feed"),
      net::ERR_CONNECTION_REFUSED));
  EXPECT_TRUE(ShouldInterceptFailedNavigation(
      ui_origin, GURL("http://127.0.0.1:3002/thread"), net::ERR_TIMED_OUT));

  EXPECT_FALSE(ShouldInterceptFailedNavigation(
      ui_origin, GURL("https://example.com/"), net::ERR_CONNECTION_REFUSED));
  EXPECT_FALSE(ShouldInterceptFailedNavigation(
      ui_origin, GURL("chrome://magican-offline/"),
      net::ERR_CONNECTION_REFUSED));
  EXPECT_FALSE(ShouldInterceptFailedNavigation(
      ui_origin, GURL("http://127.0.0.1:3002/feed"), net::ERR_ABORTED));
}

TEST(OfflineUiTest, ServesResourcesWithQueryAndFragment) {
  EXPECT_NE(ResourceForRequestPath("").find("Start Magican"),
            std::string_view::npos);
  EXPECT_NE(ResourceForRequestPath("?target=%2Ffeed").find("Start Magican"),
            std::string_view::npos);
  EXPECT_NE(
      ResourceForRequestPath("offline.js?target=%2Fthread").find("chrome.send"),
      std::string_view::npos);
  EXPECT_NE(ResourceForRequestPath("offline.css#v1").find("--bg-base"),
            std::string_view::npos);
  EXPECT_TRUE(ResourceForRequestPath("missing.js?target=%2Ffeed").empty());
}

TEST(OfflineUiTest, RejectsThirdPartyWebInitiatorsForOfflineThrottle) {
  const GURL ui_origin("http://127.0.0.1:3002");
  const url::Origin ui = url::Origin::Create(ui_origin);
  const url::Origin website = url::Origin::Create(GURL("https://evil.example/"));
  const url::Origin opaque;

  EXPECT_TRUE(IsAllowedOfflineThrottleInitiator(
      /*is_renderer_initiated=*/false, std::nullopt, ui_origin));
  EXPECT_TRUE(IsAllowedOfflineThrottleInitiator(
      /*is_renderer_initiated=*/true, ui, ui_origin));

  EXPECT_FALSE(IsAllowedOfflineThrottleInitiator(
      /*is_renderer_initiated=*/true, website, ui_origin));
  EXPECT_FALSE(IsAllowedOfflineThrottleInitiator(
      /*is_renderer_initiated=*/true, opaque, ui_origin));
  EXPECT_FALSE(IsAllowedOfflineThrottleInitiator(
      /*is_renderer_initiated=*/true, std::nullopt, ui_origin));
}

TEST(OfflineUiTest, ThemesStylesheetFromStoredThemeNotOsMode) {
  const std::string sorbet = ThemedOfflineCss("sorbet");
  EXPECT_NE(sorbet.find("color-scheme: light;"), std::string::npos);
  EXPECT_NE(sorbet.find("--bg-base: #fff9f4;"), std::string::npos);
  EXPECT_NE(sorbet.find("--accent-primary: #e8505f;"), std::string::npos);

  const std::string dark = ThemedOfflineCss("sorbet-dark");
  EXPECT_NE(dark.find("color-scheme: dark;"), std::string::npos);
  EXPECT_NE(dark.find("--bg-base: #1d1622;"), std::string::npos);

  // Unknown, empty and oversized ids fall back to the default theme.
  EXPECT_EQ(ThemedOfflineCss("no-such-theme"), sorbet);
  EXPECT_EQ(ThemedOfflineCss(""), sorbet);
  EXPECT_EQ(ThemedOfflineCss(std::string(200, 'x')), sorbet);
}

}  // namespace magican::offline
