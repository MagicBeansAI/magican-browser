// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/page_text_route.h"

#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::menus {
namespace {

const GURL kLocal("http://127.0.0.1:3002/");
constexpr char kLocalOrigin[] = "http://127.0.0.1:3002";

TEST(PageTextRouteFenceTest, AdmitsTheOnDeviceEngineTheComposerPageCameFrom) {
  PageTextRouteFence fence;
  EXPECT_TRUE(fence.Admit(kLocal, 7, kLocalOrigin));
  EXPECT_TRUE(fence.Confirm(kLocal, 7, kLocalOrigin));
  // A default port may be written or left out on the page side.
  EXPECT_TRUE(fence.Confirm(kLocal, 7, "http://127.0.0.1:3002/"));
  PageTextRouteFence ipv6;
  EXPECT_TRUE(ipv6.Admit(GURL("http://[::1]:3002/"), 1, "http://[::1]:3002"));
}

TEST(PageTextRouteFenceTest, RefusesARemoteSelectedEngine) {
  PageTextRouteFence fence;
  const GURL remote("https://engine.example/");
  // Even a page served from that same remote origin gets no text.
  EXPECT_FALSE(fence.Admit(remote, 3, "https://engine.example"));
  EXPECT_FALSE(fence.Confirm(remote, 3, "https://engine.example"));
  // A hostname, including localhost, is not the loopback literal.
  EXPECT_FALSE(fence.Admit(GURL("http://localhost:3002/"), 3,
                           "http://localhost:3002"));
  EXPECT_FALSE(fence.Admit(GURL("https://192.168.1.4:3002/"), 3,
                           "https://192.168.1.4:3002"));
}

TEST(PageTextRouteFenceTest, RefusesAPageOriginThatIsNotTheSelectedEngine) {
  PageTextRouteFence fence;
  // The page's request would go to its own origin, not to the local engine.
  EXPECT_FALSE(fence.Admit(kLocal, 7, "https://engine.example"));
  EXPECT_FALSE(fence.Admit(kLocal, 7, "http://127.0.0.1:3003"));
  EXPECT_FALSE(fence.Admit(kLocal, 7, ""));
  EXPECT_FALSE(fence.Admit(kLocal, 7, "not an origin"));
  EXPECT_FALSE(fence.Admit(GURL(), 7, kLocalOrigin));
  EXPECT_FALSE(fence.Admit(GURL("http://user:pw@127.0.0.1:3002/"), 7,
                           kLocalOrigin));
}

TEST(PageTextRouteFenceTest, ARouteSwitchAfterTheReadDropsTheText) {
  PageTextRouteFence fence;
  ASSERT_TRUE(fence.Admit(kLocal, 7, kLocalOrigin));
  // Settings moved the engine to another local port: a new revision.
  EXPECT_FALSE(fence.Confirm(GURL("http://127.0.0.1:3010/"), 8,
                             "http://127.0.0.1:3010"));
  // The same URL written again is still a new route.
  EXPECT_FALSE(fence.Confirm(kLocal, 8, kLocalOrigin));
  // Settings moved the engine off this device.
  EXPECT_FALSE(fence.Confirm(GURL("https://engine.example/"), 8,
                             "https://engine.example"));
  EXPECT_FALSE(fence.Confirm(GURL("https://engine.example/"), 7, kLocalOrigin));
  // The page that asked is still on the admitted route.
  EXPECT_TRUE(fence.Confirm(kLocal, 7, kLocalOrigin));
}

TEST(PageTextRouteFenceTest, AFailedAdmitForgetsAnEarlierOne) {
  PageTextRouteFence fence;
  ASSERT_TRUE(fence.Admit(kLocal, 7, kLocalOrigin));
  EXPECT_FALSE(fence.Admit(GURL("https://engine.example/"), 8,
                           "https://engine.example"));
  EXPECT_FALSE(fence.Confirm(kLocal, 7, kLocalOrigin));
}

TEST(PageTextRouteFenceTest, NothingIsConfirmedBeforeAnAdmitOrAfterClear) {
  PageTextRouteFence fence;
  EXPECT_FALSE(fence.Confirm(kLocal, 7, kLocalOrigin));
  ASSERT_TRUE(fence.Admit(kLocal, 7, kLocalOrigin));
  fence.Clear();
  EXPECT_FALSE(fence.Confirm(kLocal, 7, kLocalOrigin));
}

}  // namespace
}  // namespace magican::menus
