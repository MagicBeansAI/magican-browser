// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/page_text_route.h"

#include <stddef.h>

#include <string>
#include <vector>

#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::menus {
namespace {

const GURL kLocal("http://127.0.0.1:3002/");
constexpr char kLocalOrigin[] = "http://127.0.0.1:3002";

TEST(PageTextRouteFenceTest, AdmitsTheOnDeviceEngineTheComposerPageCameFrom) {
  PageTextRouteFence fence;
  const std::string permit = fence.Admit(kLocal, 7, kLocalOrigin);
  ASSERT_FALSE(permit.empty());
  EXPECT_TRUE(fence.Knows(permit));
  EXPECT_TRUE(fence.Confirm(permit, kLocal, 7, kLocalOrigin));
  // A default port may be written or left out on the page side.
  EXPECT_TRUE(fence.Confirm(permit, kLocal, 7, "http://127.0.0.1:3002/"));
  PageTextRouteFence ipv6;
  EXPECT_FALSE(ipv6.Admit(GURL("http://[::1]:3002/"), 1, "http://[::1]:3002")
                   .empty());
}

TEST(PageTextRouteFenceTest, RefusesARemoteSelectedEngine) {
  PageTextRouteFence fence;
  const GURL remote("https://engine.example/");
  // Even a page served from that same remote origin gets no permit.
  EXPECT_TRUE(fence.Admit(remote, 3, "https://engine.example").empty());
  EXPECT_FALSE(fence.Confirm("1", remote, 3, "https://engine.example"));
  // A hostname, including localhost, is not the loopback literal.
  EXPECT_TRUE(fence.Admit(GURL("http://localhost:3002/"), 3,
                          "http://localhost:3002")
                  .empty());
  EXPECT_TRUE(fence.Admit(GURL("https://192.168.1.4:3002/"), 3,
                          "https://192.168.1.4:3002")
                  .empty());
}

TEST(PageTextRouteFenceTest, RefusesAPageOriginThatIsNotTheSelectedEngine) {
  PageTextRouteFence fence;
  // The page's request would go to its own origin, not to the local engine.
  EXPECT_TRUE(fence.Admit(kLocal, 7, "https://engine.example").empty());
  EXPECT_TRUE(fence.Admit(kLocal, 7, "http://127.0.0.1:3003").empty());
  EXPECT_TRUE(fence.Admit(kLocal, 7, "").empty());
  EXPECT_TRUE(fence.Admit(kLocal, 7, "not an origin").empty());
  EXPECT_TRUE(fence.Admit(GURL(), 7, kLocalOrigin).empty());
  EXPECT_TRUE(fence.Admit(GURL("http://user:pw@127.0.0.1:3002/"), 7,
                          kLocalOrigin)
                  .empty());
}

TEST(PageTextRouteFenceTest, ARouteSwitchAfterTheReadDropsTheText) {
  PageTextRouteFence fence;
  const std::string permit = fence.Admit(kLocal, 7, kLocalOrigin);
  ASSERT_FALSE(permit.empty());
  // Settings moved the engine to another local port: a new revision.
  EXPECT_FALSE(fence.Confirm(permit, GURL("http://127.0.0.1:3010/"), 8,
                             "http://127.0.0.1:3010"));
  // The same URL written again is still a new route.
  EXPECT_FALSE(fence.Confirm(permit, kLocal, 8, kLocalOrigin));
  // Settings moved the engine off this device.
  EXPECT_FALSE(fence.Confirm(permit, GURL("https://engine.example/"), 8,
                             "https://engine.example"));
  EXPECT_FALSE(fence.Confirm(permit, GURL("https://engine.example/"), 7,
                             kLocalOrigin));
  // The page that asked is still on the admitted route.
  EXPECT_TRUE(fence.Confirm(permit, kLocal, 7, kLocalOrigin));
}

TEST(PageTextRouteFenceTest, OverlappingReadsEachKeepTheirOwnRoute) {
  PageTextRouteFence fence;
  // Capture A admits revision 1, the route moves while its script runs, and
  // capture B admits revision 2 for the same loopback origin.
  const std::string a = fence.Admit(kLocal, 1, kLocalOrigin);
  const std::string b = fence.Admit(kLocal, 2, kLocalOrigin);
  ASSERT_FALSE(a.empty());
  ASSERT_FALSE(b.empty());
  EXPECT_NE(a, b);
  // A is rejected on every later check, whichever revision the route shows now.
  EXPECT_FALSE(fence.Knows(a));
  EXPECT_FALSE(fence.Confirm(a, kLocal, 1, kLocalOrigin));
  EXPECT_FALSE(fence.Confirm(a, kLocal, 2, kLocalOrigin));
  // B is the one that passes.
  EXPECT_TRUE(fence.Confirm(b, kLocal, 2, kLocalOrigin));
  EXPECT_FALSE(fence.Confirm(b, kLocal, 1, kLocalOrigin));
}

TEST(PageTextRouteFenceTest, OverlappingReadsOnTheSameRouteBothPass) {
  PageTextRouteFence fence;
  const std::string a = fence.Admit(kLocal, 4, kLocalOrigin);
  const std::string b = fence.Admit(kLocal, 4, kLocalOrigin);
  EXPECT_NE(a, b);
  EXPECT_TRUE(fence.Confirm(a, kLocal, 4, kLocalOrigin));
  EXPECT_TRUE(fence.Confirm(b, kLocal, 4, kLocalOrigin));
  // A route switch seen at confirm time rejects both.
  EXPECT_FALSE(fence.Confirm(a, kLocal, 5, kLocalOrigin));
  EXPECT_FALSE(fence.Confirm(b, kLocal, 5, kLocalOrigin));
}

TEST(PageTextRouteFenceTest, ARemoteAdmitAfterALocalOneRetiresItsPermit) {
  PageTextRouteFence fence;
  const std::string a = fence.Admit(kLocal, 7, kLocalOrigin);
  EXPECT_TRUE(fence.Admit(GURL("https://engine.example/"), 8,
                          "https://engine.example")
                  .empty());
  EXPECT_FALSE(fence.Knows(a));
  EXPECT_FALSE(fence.Confirm(a, kLocal, 7, kLocalOrigin));
}

TEST(PageTextRouteFenceTest, ForgedOrMalformedPermitsConfirmNothing) {
  PageTextRouteFence fence;
  const std::string permit = fence.Admit(kLocal, 7, kLocalOrigin);
  ASSERT_FALSE(permit.empty());
  for (const char* forged : {"", "0", "99", "-1", "+1", " 1", "1 ", "01",
                             "1x", "abc", "18446744073709551616"}) {
    EXPECT_FALSE(fence.Confirm(forged, kLocal, 7, kLocalOrigin)) << forged;
    EXPECT_FALSE(fence.Knows(forged)) << forged;
  }
}

TEST(PageTextRouteFenceTest, KeepsAtMostAFewPermitsAndRetiresTheOldest) {
  PageTextRouteFence fence;
  std::vector<std::string> permits;
  for (size_t i = 0; i < PageTextRouteFence::kMaxPermits + 2; ++i) {
    permits.push_back(fence.Admit(kLocal, 7, kLocalOrigin));
  }
  EXPECT_FALSE(fence.Knows(permits.front()));
  EXPECT_FALSE(fence.Confirm(permits.front(), kLocal, 7, kLocalOrigin));
  EXPECT_TRUE(fence.Confirm(permits.back(), kLocal, 7, kLocalOrigin));
}

TEST(PageTextRouteFenceTest, AFailedAdmitForgetsAnEarlierOne) {
  PageTextRouteFence fence;
  const std::string permit = fence.Admit(kLocal, 7, kLocalOrigin);
  ASSERT_FALSE(permit.empty());
  EXPECT_TRUE(fence.Admit(GURL("https://engine.example/"), 8,
                          "https://engine.example")
                  .empty());
  EXPECT_FALSE(fence.Confirm(permit, kLocal, 7, kLocalOrigin));
}

TEST(PageTextRouteFenceTest, NothingIsConfirmedBeforeAnAdmitOrAfterClear) {
  PageTextRouteFence fence;
  EXPECT_FALSE(fence.Confirm("1", kLocal, 7, kLocalOrigin));
  const std::string permit = fence.Admit(kLocal, 7, kLocalOrigin);
  ASSERT_FALSE(permit.empty());
  fence.Clear();
  EXPECT_FALSE(fence.Knows(permit));
  EXPECT_FALSE(fence.Confirm(permit, kLocal, 7, kLocalOrigin));
}

}  // namespace
}  // namespace magican::menus
