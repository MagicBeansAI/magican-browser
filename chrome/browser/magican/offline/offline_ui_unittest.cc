// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/offline/offline_ui.h"

#include "net/base/net_errors.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::offline {

TEST(OfflineUiTest, SanitizesValidRelativeTargetsOnly) {
  EXPECT_EQ(SanitizeOfflineTargetPath("/feed"), "/feed");
  EXPECT_EQ(SanitizeOfflineTargetPath(" /thread?thread=abc#tab=2 "),
            "/thread?thread=abc#tab=2");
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

}  // namespace magican::offline
