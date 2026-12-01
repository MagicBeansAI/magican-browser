// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/side_panel/magican/magican_side_panel_coordinator.h"

#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

TEST(MagicanSidePanelCoordinatorTest, ResolveUiOriginAcceptsLoopbackHttpOnly) {
  EXPECT_EQ(
      MagicanSidePanelCoordinator::ResolveUiOrigin(""),
      GURL("http://127.0.0.1:3002"));
  EXPECT_EQ(
      MagicanSidePanelCoordinator::ResolveUiOrigin("http://localhost:5173"),
      GURL("http://localhost:5173"));
  EXPECT_EQ(
      MagicanSidePanelCoordinator::ResolveUiOrigin("https://127.0.0.1:3002"),
      GURL("https://127.0.0.1:3002"));
  EXPECT_EQ(
      MagicanSidePanelCoordinator::ResolveUiOrigin("https://evil.example"),
      GURL("http://127.0.0.1:3002"));
  EXPECT_EQ(
      MagicanSidePanelCoordinator::ResolveUiOrigin("http://user@127.0.0.1:3002"),
      GURL("http://127.0.0.1:3002"));
  EXPECT_EQ(
      MagicanSidePanelCoordinator::ResolveUiOrigin("http://127.0.0.1:3002/path"),
      GURL("http://127.0.0.1:3002"));
}

TEST(MagicanSidePanelCoordinatorTest, ConfinesNavigationsToUiOrigin) {
  const GURL ui_origin("http://127.0.0.1:3002");

  EXPECT_TRUE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("http://127.0.0.1:3002/side-panel#tab=42")));
  EXPECT_TRUE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("http://127.0.0.1:3002/login?redirectTo=/side-panel")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("https://example.com/")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("http://localhost:3002/side-panel")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("http://user@127.0.0.1:3002/side-panel")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("chrome://settings")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("javascript:alert(1)")));
}

TEST(MagicanSidePanelCoordinatorTest, FormatsStrictTabFragmentByEligibility) {
  const GURL ui_origin("http://127.0.0.1:3002");

  EXPECT_EQ(
      MagicanSidePanelCoordinator::FormatTabFragment(
          ui_origin, GURL("https://news.ycombinator.com/"),
          GURL("https://news.ycombinator.com/"),
          /*is_off_the_record=*/false, 42),
      "tab=42");

  // Incognito, invalid id, non-HTTP(S), and Magician UI origins yield empty "tab=".
  EXPECT_EQ(
      MagicanSidePanelCoordinator::FormatTabFragment(
          ui_origin, GURL("https://news.ycombinator.com/"),
          GURL("https://news.ycombinator.com/"),
          /*is_off_the_record=*/true, 42),
      "tab=");
  EXPECT_EQ(
      MagicanSidePanelCoordinator::FormatTabFragment(
          ui_origin, GURL("https://news.ycombinator.com/"),
          GURL("https://news.ycombinator.com/"),
          /*is_off_the_record=*/false, 0),
      "tab=");
  EXPECT_EQ(
      MagicanSidePanelCoordinator::FormatTabFragment(
          ui_origin, GURL("chrome://settings"), GURL("chrome://settings"),
          /*is_off_the_record=*/false, 42),
      "tab=");
  EXPECT_EQ(
      MagicanSidePanelCoordinator::FormatTabFragment(
          ui_origin, GURL("http://127.0.0.1:3002/chat"),
          GURL("http://127.0.0.1:3002/chat"),
          /*is_off_the_record=*/false, 42),
      "tab=");
  EXPECT_EQ(
      MagicanSidePanelCoordinator::FormatTabFragment(
          GURL("http://localhost:5173"), GURL("http://localhost:5173/work"),
          GURL("http://localhost:5173/work"),
          /*is_off_the_record=*/false, 42),
      "tab=");
  EXPECT_EQ(
      MagicanSidePanelCoordinator::FormatTabFragment(
          ui_origin, GURL("https://example.com/"),
          GURL("http://127.0.0.1:3002/login"),
          /*is_off_the_record=*/false, 42),
      "tab=");
}

// C2 swap r2 (I1, I2): the push compares with what the panel committed only.
TEST(MagicanSidePanelCoordinatorTest, PushesTheFragmentTheCommittedPageLacks) {
  const GURL ui_origin("http://127.0.0.1:3002");

  // After a login round trip the panel page committed without its hash.
  EXPECT_EQ(GURL("http://127.0.0.1:3002/side-panel#tab=42"),
            MagicanSidePanelCoordinator::FragmentPushTarget(
                ui_origin, GURL("http://127.0.0.1:3002/side-panel"), "tab=42"));
  // A stale in-flight push committed after the user switched back: the
  // committed ref is corrected, whatever was pushed before.
  EXPECT_EQ(
      GURL("http://127.0.0.1:3002/side-panel#tab=7"),
      MagicanSidePanelCoordinator::FragmentPushTarget(
          ui_origin, GURL("http://127.0.0.1:3002/side-panel#tab=9"), "tab=7"));
  EXPECT_EQ(
      GURL("http://127.0.0.1:3002/side-panel/#tab="),
      MagicanSidePanelCoordinator::FragmentPushTarget(
          ui_origin, GURL("http://127.0.0.1:3002/side-panel/#tab=9"), "tab="));
  // Already right: nothing to push.
  EXPECT_FALSE(MagicanSidePanelCoordinator::FragmentPushTarget(
      ui_origin, GURL("http://127.0.0.1:3002/side-panel#tab=42"), "tab=42"));
  // Not the panel page, or not on the UI origin: never pushed.
  EXPECT_FALSE(MagicanSidePanelCoordinator::FragmentPushTarget(
      ui_origin, GURL("http://127.0.0.1:3002/login"), "tab=42"));
  EXPECT_FALSE(MagicanSidePanelCoordinator::FragmentPushTarget(
      ui_origin, GURL("https://example.com/side-panel"), "tab=42"));
}
