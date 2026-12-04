// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/browser_ui/browser_ui.h"

#include "chrome/common/magican_ui_origin.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::browser_ui {

TEST(MagicanBrowserUiTest, ResolvesStaticAssetsAndSpaRoutes) {
  EXPECT_EQ("index.html", ResolveAssetPath("home", false));
  EXPECT_EQ("index.html", ResolveAssetPath("today", false));
  EXPECT_EQ("index.html", ResolveAssetPath("thread/sample", false));
  EXPECT_EQ("_app/immutable/entry/start.js",
            ResolveAssetPath("_app/immutable/entry/start.js", true));
  EXPECT_TRUE(ResolveAssetPath("_app/immutable/missing.js", false).empty());
  EXPECT_TRUE(ResolveAssetPath("api/magician/v2/chat", false).empty());
  EXPECT_TRUE(ResolveAssetPath("health", false).empty());
  EXPECT_TRUE(ResolveAssetPath("missing.css", false).empty());
}

TEST(MagicanBrowserUiTest, PreviewRequiresPermissionAndLoopbackOrigin) {
  const GURL bundled(chrome::kPackagedMagicanUiOrigin);
  EXPECT_EQ(bundled, chrome::ResolveMagicanUiOrigin("", true));
  EXPECT_EQ(bundled,
            chrome::ResolveMagicanUiOrigin("http://127.0.0.1:5173", false));
  EXPECT_EQ(GURL("http://127.0.0.1:5173"),
            chrome::ResolveMagicanUiOrigin("http://127.0.0.1:5173", true));
  EXPECT_EQ(bundled,
            chrome::ResolveMagicanUiOrigin("https://preview.example", true));
  EXPECT_EQ(bundled,
            chrome::ResolveMagicanUiOrigin("http://localhost:5173/path", true));
}

}  // namespace magican::browser_ui
