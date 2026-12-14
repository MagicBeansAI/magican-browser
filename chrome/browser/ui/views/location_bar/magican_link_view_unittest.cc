// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/location_bar/magican_link_view.h"

#include <vector>

#include "testing/gtest/include/gtest/gtest.h"
#include "ui/gfx/geometry/rect.h"

namespace magican {
namespace {

constexpr int kIcon = 28;

// Back, Forward, Reload | site info, address | star, share.
std::vector<LinkViewControl> DesignRow() {
  return {
      {LinkViewGroup::kNavigation, kIcon},
      {LinkViewGroup::kNavigation, kIcon},
      {LinkViewGroup::kNavigation, kIcon},
      {LinkViewGroup::kPage, kIcon},
      {LinkViewGroup::kPage, 0, /*is_address=*/true},
      {LinkViewGroup::kActions, kIcon},
      {LinkViewGroup::kActions, kIcon},
  };
}

// Six icons and six gaps.
constexpr int kAdornments = 6 * kIcon + 6 * kLinkViewGap;

TEST(MagicanLinkView, HostFontMatchesTheTravelCopy) {
  static_assert(kLinkViewHostFontSize == 13);
  EXPECT_EQ(kLinkViewHostFontSize, 13);
}

TEST(MagicanLinkView, SplitsHostFromPath) {
  const auto plain = SplitLinkViewAddress(u"fares.example/kyoto?d=1#top");
  EXPECT_EQ(plain.host, u"fares.example");
  EXPECT_EQ(plain.path, u"/kyoto?d=1#top");

  const auto secure = SplitLinkViewAddress(u"https://fares.example/kyoto");
  EXPECT_EQ(secure.host, u"fares.example");
  EXPECT_EQ(secure.path, u"/kyoto");

  const auto insecure = SplitLinkViewAddress(u"http://fares.example");
  EXPECT_EQ(insecure.host, u"fares.example");
  EXPECT_TRUE(insecure.path.empty());

  // Other schemes stay with the host, so the page's origin is never cut.
  const auto settings = SplitLinkViewAddress(u"chrome://settings/people");
  EXPECT_EQ(settings.host, u"chrome://settings");
  EXPECT_EQ(settings.path, u"/people");

  // The magican app alias keeps the app in the host: it is the identity the
  // capsule never truncates, and only the route/query/ref elide.
  const auto app = SplitLinkViewAddress(u"magican://apps/install_9f/watch?d=1");
  EXPECT_EQ(app.host, u"magican://apps/install_9f");
  EXPECT_EQ(app.path, u"/watch?d=1");

  const auto app_root = SplitLinkViewAddress(u"magican://apps/install_9f");
  EXPECT_EQ(app_root.host, u"magican://apps/install_9f");
  EXPECT_TRUE(app_root.path.empty());

  const auto empty = SplitLinkViewAddress(u"");
  EXPECT_TRUE(empty.host.empty());
  EXPECT_TRUE(empty.path.empty());
}

TEST(MagicanLinkView, AdornmentsAndMinimumCountEveryControl) {
  EXPECT_EQ(LinkViewAdornmentWidth({}), 0);
  EXPECT_EQ(LinkViewAdornmentWidth(DesignRow()), kAdornments);
  EXPECT_EQ(LinkViewMinimumWidth(DesignRow()),
            kAdornments + kLinkViewHostFloor + 2 * kLinkViewInset);
}

TEST(MagicanLinkView, CapsuleCentresOnThePageAxis) {
  // The page column's centre is right of the toolbar's centre (Loom open).
  const LinkViewSpan span = PlaceLinkViewCapsule(0, 1000, 600, 400, 200);
  EXPECT_EQ(span, (LinkViewSpan{400, 400}));
  EXPECT_EQ(span.x + span.width / 2, 600);
}

TEST(MagicanLinkView, CapsuleShiftsInsteadOfShrinkingBelowItsMinimum) {
  // Only 2 * 100 fits symmetrically; the minimum wins and the capsule moves.
  const LinkViewSpan span = PlaceLinkViewCapsule(0, 1000, 900, 400, 300);
  EXPECT_EQ(span, (LinkViewSpan{700, 300}));
  // It never leaves the space.
  EXPECT_EQ(PlaceLinkViewCapsule(10, 100, 50, 400, 300),
            (LinkViewSpan{10, 100}));
  EXPECT_EQ(PlaceLinkViewCapsule(0, -5, 0, 400, 300), (LinkViewSpan{0, 0}));
}

TEST(MagicanLinkView, WideRowShowsEverythingInOrderWithGroupRules) {
  const LinkViewRow row = PlanLinkViewRow(0, 2000, 1000, DesignRow(),
                                          /*host_width=*/100,
                                          /*path_width=*/60);
  EXPECT_EQ(row.capsule.width, kAdornments + 160 + 2 * kLinkViewInset);
  EXPECT_EQ(row.capsule.x + row.capsule.width / 2, 1000);
  EXPECT_EQ(row.host_width, 100);
  EXPECT_EQ(row.path_width, 60);
  ASSERT_EQ(row.controls.size(), 7u);
  EXPECT_EQ(row.controls[0].x, row.capsule.x + kLinkViewInset);
  for (size_t i = 1; i < row.controls.size(); ++i) {
    EXPECT_EQ(row.controls[i].x, row.controls[i - 1].right() + kLinkViewGap);
  }
  EXPECT_EQ(row.controls[4].width, 160);
  EXPECT_EQ(row.controls.back().right(), row.capsule.right() - kLinkViewInset);
  // After Reload, and after the address.
  ASSERT_EQ(row.rules.size(), 2u);
  EXPECT_EQ(row.rules[0], row.controls[2].right() + kLinkViewGap / 2);
  EXPECT_EQ(row.rules[1], row.controls[4].right() + kLinkViewGap / 2);
}

TEST(MagicanLinkView, PathTruncatesBeforeHost) {
  // Room for the host and 20px of path.
  const int space = kAdornments + 100 + 20 + 2 * kLinkViewInset;
  const LinkViewRow row = PlanLinkViewRow(0, space, space / 2, DesignRow(),
                                          /*host_width=*/100,
                                          /*path_width=*/300);
  EXPECT_EQ(row.capsule, (LinkViewSpan{0, space}));
  EXPECT_EQ(row.host_width, 100);
  EXPECT_EQ(row.path_width, 20);
}

TEST(MagicanLinkView, NarrowRowKeepsEveryControlAndElidesTheHostLast) {
  // Narrower than controls + host: the path is gone, the host gets the rest
  // and every other control keeps its full width.
  const int space = kAdornments + 50 + 2 * kLinkViewInset;
  const LinkViewRow row = PlanLinkViewRow(0, space, space / 2, DesignRow(),
                                          /*host_width=*/100,
                                          /*path_width=*/300,
                                          /*minimum_host_width=*/50);
  EXPECT_EQ(row.host_width, 50);
  EXPECT_EQ(row.path_width, 0);
  for (size_t i = 0; i < row.controls.size(); ++i) {
    EXPECT_EQ(row.controls[i].width, i == 4 ? 50 : kIcon) << i;
  }
  EXPECT_EQ(row.controls.back().right(), space - kLinkViewInset);
}

TEST(MagicanLinkView, ToolbarMinimumMatchesTheCapsuleReservation) {
  const auto controls = DesignRow();
  const int space = LinkViewMinimumWidth(controls);
  const LinkViewRow row = PlanLinkViewRow(0, space, space / 2, controls,
                                          /*host_width=*/200,
                                          /*path_width=*/300,
                                          kLinkViewHostFloor);
  EXPECT_EQ(row.host_width, kLinkViewHostFloor);
  EXPECT_EQ(row.path_width, 0);
  EXPECT_EQ(row.controls.back().width, kIcon);
  EXPECT_EQ(row.controls.back().right(), space - kLinkViewInset);
  EXPECT_EQ(row.rules.size(), 2u);
}

TEST(MagicanLinkView, NarrowGapsKeepLongHostCentredWithPageActions) {
  const auto controls = DesignRow();
  const int space = LinkViewMinimumWidth(controls);
  const int page_axis = space / 2;
  constexpr int kFullHost = kLinkViewHostFloor + 6 * 2;
  const LinkViewRow row =
      PlanLinkViewRow(0, space, page_axis, controls, kFullHost,
                      /*path_width=*/300, kLinkViewHostFloor);
  EXPECT_EQ(row.capsule.x + row.capsule.width / 2, page_axis);
  EXPECT_EQ(row.host_width, kFullHost);
  EXPECT_EQ(row.path_width, 0);
  ASSERT_EQ(row.controls.size(), 7u);
  EXPECT_EQ(row.controls[4].width, kFullHost);
  EXPECT_EQ(row.controls[5].x - row.controls[4].right(), 2);
  EXPECT_EQ(row.controls[6].width, kIcon);
  EXPECT_EQ(row.controls[6].right(), row.capsule.right() - kLinkViewInset);
}

TEST(MagicanLinkView, ShortfallUsesGapsBeforeLosingHostOrActions) {
  const auto controls = DesignRow();
  const int shortfall = 6 * kLinkViewGap;
  const int space = LinkViewMinimumWidth(controls) - shortfall;
  const LinkViewRow row = PlanLinkViewRow(0, space, space / 2, controls,
                                          /*host_width=*/200,
                                          /*path_width=*/300,
                                          kLinkViewHostFloor);
  EXPECT_EQ(row.host_width, kLinkViewHostFloor);
  EXPECT_EQ(row.path_width, 0);
  EXPECT_EQ(row.controls.back().width, kIcon);
  EXPECT_EQ(row.controls.back().right(), space - kLinkViewInset);
  EXPECT_TRUE(row.rules.empty());
}

TEST(MagicanLinkView, AsymmetricCapsuleUsesOnlyEnoughSpaceForTheFullHost) {
  constexpr int kSpace = 600;
  constexpr int kPageAxis = 380;
  constexpr int kFullHost = 320;
  constexpr int kFullHostMinimum = 6 * kIcon + kFullHost + 2 * kLinkViewInset;
  ASSERT_GT(kFullHostMinimum, 2 * (kSpace - kPageAxis));

  const LinkViewRow row =
      PlanLinkViewRow(0, kSpace, kPageAxis, DesignRow(), kFullHost,
                      /*path_width=*/300, kLinkViewHostFloor);

  EXPECT_EQ(row.capsule,
            (LinkViewSpan{kSpace - kFullHostMinimum, kFullHostMinimum}));
  EXPECT_EQ(row.host_width, kFullHost);
  EXPECT_EQ(row.path_width, 0);
  ASSERT_EQ(row.controls.size(), 7u);
  for (size_t i = 0; i < row.controls.size(); ++i) {
    EXPECT_EQ(row.controls[i].width, i == 4 ? kFullHost : kIcon) << i;
  }
}

TEST(MagicanLinkView, RulesOnlyBetweenGroupsThatAreShown) {
  // No page actions: one rule, after Reload.
  std::vector<LinkViewControl> controls = DesignRow();
  controls.resize(5);
  const LinkViewRow row = PlanLinkViewRow(0, 2000, 1000, controls, 100, 0);
  ASSERT_EQ(row.rules.size(), 1u);
  EXPECT_EQ(row.rules[0], row.controls[2].right() + kLinkViewGap / 2);
}

TEST(MagicanLinkView, HostWidthNeverExceedsTheAddress) {
  EXPECT_EQ(LinkViewHostWidth(200, 100), 100);
  EXPECT_EQ(LinkViewHostWidth(60, 100), 60);
  EXPECT_EQ(LinkViewHostWidth(-4, 100), 0);
}

TEST(MagicanLinkView, PaintMatchesTheDesignCapsule) {
  // tabs-two-kinds.html rule 7: 32% edge, 6% halo, 30% glow, 4px halo.
  EXPECT_FLOAT_EQ(kLinkViewEdgeAccent, 0.32f);
  EXPECT_EQ(kLinkViewHaloWidth, 4);
  EXPECT_NEAR(kLinkViewHaloAlpha / 255.0, 0.06, 0.005);
  EXPECT_NEAR(kLinkViewGlowAlpha / 255.0, 0.30, 0.005);
}

TEST(MagicanLinkView, GlowBlursAShapeShrunkByTheNegativeSpread) {
  const gfx::Rect capsule(100, 3, 400, 34);
  EXPECT_EQ(LinkViewGlowShape(capsule), gfx::Rect(110, 13, 380, 14));
  EXPECT_EQ(LinkViewGlowRadius(17), 7);
  // Smaller than the spread: an empty shape, never a negative one.
  EXPECT_TRUE(LinkViewGlowShape(gfx::Rect(0, 0, 12, 12)).IsEmpty());
  EXPECT_EQ(LinkViewGlowRadius(6), 0);
  // The shape stays under the capsule even after the glow's offset.
  gfx::Rect offset = LinkViewGlowShape(capsule);
  offset.Offset(0, kLinkViewGlowOffsetY);
  EXPECT_TRUE(capsule.Contains(offset));
}

}  // namespace
}  // namespace magican
