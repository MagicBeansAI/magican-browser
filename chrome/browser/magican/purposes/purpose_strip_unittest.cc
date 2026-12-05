// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/purposes/purpose_strip.h"

#include "base/json/json_reader.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::purposes {
namespace {

using tab_groups::TabGroupPurposeKind;

PurposeTab Tab(int32_t id,
               TabGroupPurposeKind purpose,
               bool active,
               bool pinned = false,
               bool discarded = false) {
  PurposeTab tab;
  tab.session_id = id;
  tab.purpose = purpose;
  tab.title = "t" + std::to_string(id);
  tab.pinned = pinned;
  tab.discarded = discarded;
  tab.active = active;
  return tab;
}

TEST(PurposeStripTest, TwoPurposesPaintOneBackgroundChip) {
  const PurposeTab tabs[] = {
      Tab(1, TabGroupPurposeKind::kThread, /*active=*/true),
      Tab(2, TabGroupPurposeKind::kThread, /*active=*/false),
      Tab(3, TabGroupPurposeKind::kTask, /*active=*/false),
      Tab(4, TabGroupPurposeKind::kTask, /*active=*/false, /*pinned=*/true),
  };
  const PurposeStripLayout layout = LayoutPurposeStrip(base::span(tabs));
  EXPECT_EQ(layout.expanded, TabGroupPurposeKind::kThread);
  EXPECT_FALSE(BackgroundGroupCollapsed(layout.expanded,
                                        TabGroupPurposeKind::kThread));
  EXPECT_TRUE(BackgroundGroupCollapsed(layout.expanded,
                                       TabGroupPurposeKind::kTask));
  ASSERT_EQ(layout.chips.size(), 1u);
  EXPECT_EQ(layout.chips[0].kind, PurposeChipKind::kTask);
  EXPECT_EQ(layout.chips[0].count, 1);
  EXPECT_EQ(layout.visible_session_ids, (std::vector<int32_t>{1, 2, 4}));
}

TEST(PurposeStripTest, DiscardKeepsSessionIdAndPinnedIsNotDiscarded) {
  PurposeTab rested = Tab(9, TabGroupPurposeKind::kLesson, /*active=*/false);
  EXPECT_TRUE(MarkRested(rested));
  EXPECT_EQ(rested.session_id, 9);
  EXPECT_TRUE(rested.discarded);
  EXPECT_FALSE(MarkRested(rested));

  PurposeTab pinned = Tab(8, TabGroupPurposeKind::kLesson, /*active=*/false,
                          /*pinned=*/true);
  const int32_t pinned_id = pinned.session_id;
  EXPECT_FALSE(CanRestTab(pinned));
  EXPECT_FALSE(MarkRested(pinned));
  EXPECT_FALSE(pinned.discarded);
  EXPECT_EQ(pinned.session_id, pinned_id);

  PurposeTab unknown;
  unknown.session_id = 0;
  EXPECT_FALSE(MarkRested(unknown));

  const PurposeTab tabs[] = {rested, pinned};
  const PurposeStripLayout layout = LayoutPurposeStrip(base::span(tabs));
  EXPECT_EQ(layout.visible_session_ids, (std::vector<int32_t>{8}));
  ASSERT_EQ(layout.chips.size(), 1u);
  EXPECT_EQ(layout.chips[0].kind, PurposeChipKind::kResting);
  EXPECT_EQ(layout.chips[0].count, 1);
}

TEST(PurposeStripTest, OpeningTheOverviewIsNotLooseConfirm) {
  const PurposeTab tabs[] = {
      Tab(12, TabGroupPurposeKind::kLoose, /*active=*/true),
      Tab(13, TabGroupPurposeKind::kThread, /*active=*/false),
  };
  const PurposeStripLayout layout = LayoutPurposeStrip(base::span(tabs));
  const GURL url = OverviewDocumentUrl(base::span(tabs), layout.expanded);
  EXPECT_EQ(url.path(), "/tab-overview");
  EXPECT_TRUE(url.SchemeIs("chrome-untrusted"));
  EXPECT_EQ(url.host(), "magican-app");
  const OverviewRequest opened = ParseOverviewFragment(url.ref());
  EXPECT_EQ(opened.kind, OverviewRequestKind::kOpen);
  EXPECT_EQ(url.ref().find("confirm-loose"), std::string::npos);

  const std::optional<std::string> json = OverviewSnapshotJson(url.ref());
  ASSERT_TRUE(json);
  const std::optional<base::DictValue> parsed =
      base::JSONReader::ReadDict(*json, base::JSON_PARSE_RFC);
  ASSERT_TRUE(parsed);
  const base::ListValue* listed = parsed->FindList("tabs");
  ASSERT_TRUE(listed);
  ASSERT_EQ(listed->size(), 2u);
  const std::optional<int> first_id = (*listed)[0].GetDict().FindInt("id");
  ASSERT_TRUE(first_id);
  EXPECT_EQ(*first_id, 12);

  EXPECT_EQ(ParseOverviewFragment("confirm-loose").kind,
            OverviewRequestKind::kConfirmLoose);
  EXPECT_EQ(ParseOverviewFragment("leave-loose").kind,
            OverviewRequestKind::kLeaveLoose);
  const OverviewRequest rest = ParseOverviewFragment("rest:13");
  EXPECT_EQ(rest.kind, OverviewRequestKind::kRest);
  EXPECT_EQ(rest.session_id, 13);
  EXPECT_EQ(ParseOverviewFragment("rest:0").kind, OverviewRequestKind::kIgnore);
  EXPECT_EQ(ParseOverviewFragment("focus:13").kind, OverviewRequestKind::kFocus);
  EXPECT_EQ(ParseOverviewFragment("close").kind, OverviewRequestKind::kClose);
}

}  // namespace
}  // namespace magican::purposes
