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
  tab.purpose_id = purpose == TabGroupPurposeKind::kLoose
                       ? "loose"
                       : "purpose-" + std::to_string(id);
  tab.purpose_label = "Label " + std::to_string(id);
  tab.title = "t" + std::to_string(id);
  tab.pinned = pinned;
  tab.discarded = discarded;
  tab.active = active;
  return tab;
}

TEST(PurposeStripTest, TwoThreadsStaySeparateGroups) {
  const PurposeTab tabs[] = {
      Tab(1, TabGroupPurposeKind::kThread, /*active=*/true),
      Tab(2, TabGroupPurposeKind::kThread, /*active=*/false),
      Tab(3, TabGroupPurposeKind::kTask, /*active=*/false),
      Tab(4, TabGroupPurposeKind::kTask, /*active=*/false, /*pinned=*/true),
  };
  const PurposeStripLayout layout = LayoutPurposeStrip(base::span(tabs));
  EXPECT_EQ(layout.expanded, TabGroupPurposeKind::kThread);
  EXPECT_EQ(layout.expanded_purpose_id, "purpose-1");
  EXPECT_EQ(layout.current_group_id, "purpose-1");
  EXPECT_FALSE(BackgroundGroupCollapsed(layout.expanded,
                                        TabGroupPurposeKind::kThread));
  EXPECT_TRUE(BackgroundGroupCollapsed(layout.expanded,
                                       TabGroupPurposeKind::kTask));
  EXPECT_FALSE(BackgroundPurposeCollapsed(layout.expanded_purpose_id,
                                          "purpose-1"));
  EXPECT_TRUE(BackgroundPurposeCollapsed(layout.expanded_purpose_id,
                                         "purpose-2"));
  ASSERT_EQ(layout.chips.size(), 2u);
  EXPECT_EQ(layout.chips[0].kind, PurposeChipKind::kThread);
  EXPECT_EQ(layout.chips[0].count, 1);
  EXPECT_EQ(layout.chips[1].kind, PurposeChipKind::kTask);
  EXPECT_EQ(layout.chips[1].count, 1);
  EXPECT_EQ(layout.visible_session_ids, (std::vector<int32_t>{1, 4}));
  ASSERT_EQ(layout.groups.size(), 4u);
  EXPECT_EQ(layout.groups[0].id, "purpose-1");
  EXPECT_EQ(layout.groups[0].label, "Label 1");
  EXPECT_EQ(layout.groups[0].count, 1);
  EXPECT_TRUE(layout.groups[0].current);
  EXPECT_EQ(layout.groups[1].id, "purpose-2");
  EXPECT_FALSE(layout.groups[1].current);
  EXPECT_EQ(layout.groups[1].session_ids, (std::vector<int32_t>{2}));
  EXPECT_EQ(layout.groups[3].count, 1);
  EXPECT_EQ(layout.groups[3].session_ids, (std::vector<int32_t>{4}));
}

TEST(PurposeStripTest, TwoThreadsFoldTheBackgroundPurpose) {
  const PurposeTab tabs[] = {
      Tab(1, TabGroupPurposeKind::kThread, /*active=*/true),
      Tab(2, TabGroupPurposeKind::kThread, /*active=*/false),
  };
  const PurposeStripLayout layout = LayoutPurposeStrip(base::span(tabs));
  EXPECT_TRUE(layout.IsExpanded(TabGroupPurposeKind::kThread, "purpose-1"));
  EXPECT_FALSE(layout.IsExpanded(TabGroupPurposeKind::kThread, "purpose-2"));
  EXPECT_EQ(layout.visible_session_ids, (std::vector<int32_t>{1}));
  ASSERT_EQ(layout.chips.size(), 1u);
  EXPECT_EQ(layout.chips[0].kind, PurposeChipKind::kThread);
  EXPECT_EQ(layout.chips[0].count, 1);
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
  ASSERT_EQ(layout.groups.size(), 2u);
  EXPECT_EQ(layout.groups[0].id, "purpose-8");
  EXPECT_EQ(layout.groups[0].count, 1);
  EXPECT_FALSE(layout.groups[0].current);
  EXPECT_EQ(layout.groups[1].id, "resting");
  EXPECT_EQ(layout.groups[1].label, "Resting");
  EXPECT_EQ(layout.groups[1].count, 1);
  EXPECT_EQ(layout.groups[1].session_ids, (std::vector<int32_t>{9}));
}

TEST(PurposeStripTest, OverviewCopiesOnlyCurrentNativeDriverAndCapture) {
  PurposeTab tabs[] = {
      Tab(12, TabGroupPurposeKind::kLoose, /*active=*/true),
      Tab(13, TabGroupPurposeKind::kThread, /*active=*/false),
  };
  tabs[0].driver = wheel::WheelDriver::kMagican;
  tabs[0].live_media_capture = true;
  const auto json = OverviewSnapshotJson(OverviewDocumentUrl(tabs, {}).ref());
  ASSERT_TRUE(json);
  const auto parsed = base::JSONReader::ReadDict(*json, base::JSON_PARSE_RFC);
  ASSERT_TRUE(parsed);
  const auto* listed = parsed->FindList("tabs");
  ASSERT_TRUE(listed);
  ASSERT_EQ(listed->size(), 2u);
  const auto* driver = (*listed)[0].GetDict().FindString("driver");
  ASSERT_TRUE(driver);
  EXPECT_EQ(*driver, "magican");
  EXPECT_EQ((*listed)[0].GetDict().FindBool("liveMediaCapture"), true);
  EXPECT_FALSE((*listed)[1].GetDict().Find("driver"));
  EXPECT_EQ((*listed)[1].GetDict().FindBool("liveMediaCapture"), false);
}

TEST(PurposeStripTest, OpeningTheOverviewIsNotLooseConfirm) {
  const PurposeTab tabs[] = {
      Tab(12, TabGroupPurposeKind::kLoose, /*active=*/true),
      Tab(13, TabGroupPurposeKind::kThread, /*active=*/false),
  };
  const PurposeStripLayout layout = LayoutPurposeStrip(base::span(tabs));
  const GURL url = OverviewDocumentUrl(base::span(tabs), {});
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

TEST(PurposeStripTest, SnapshotKeepsTwoPurposesAndTheFilingOffer) {
  PurposeTab kyoto = Tab(3, TabGroupPurposeKind::kThread, /*active=*/true);
  kyoto.purpose_id = "conv-kyoto";
  kyoto.purpose_label = "Kyoto March";
  PurposeTab books = Tab(4, TabGroupPurposeKind::kThread, /*active=*/false);
  books.purpose_id = "conv-books";
  books.purpose_label = "November books";
  PurposeTab rested = Tab(9, TabGroupPurposeKind::kLesson, /*active=*/false);
  rested.discarded = true;
  rested.purpose_id = "lesson-1";
  rested.purpose_label = "Budget alerts";

  const PurposeTab blocked_tabs[] = {kyoto, books, rested};
  LooseFilingOffer unavailable;
  unavailable.available = false;
  unavailable.reason = "Need at least two loose tabs to file.";
  const GURL blocked =
      OverviewDocumentUrl(base::span(blocked_tabs), unavailable);
  EXPECT_EQ(ParseOverviewFragment(blocked.ref()).kind,
            OverviewRequestKind::kOpen);
  EXPECT_EQ(blocked.ref().find("confirm-loose"), std::string::npos);
  const std::optional<base::DictValue> first =
      base::JSONReader::ReadDict(*OverviewSnapshotJson(blocked.ref()),
                                 base::JSON_PARSE_RFC);
  ASSERT_TRUE(first);
  EXPECT_EQ(*first->FindString("expanded"), "conv-kyoto");
  EXPECT_FALSE(first->FindBool("fileLoose").value_or(true));
  EXPECT_EQ(*first->FindString("fileLooseReason"),
            "Need at least two loose tabs to file.");
  const base::ListValue* listed = first->FindList("tabs");
  ASSERT_TRUE(listed);
  ASSERT_EQ(listed->size(), 3u);
  EXPECT_EQ(*(*listed)[0].GetDict().FindString("purposeId"), "conv-kyoto");
  EXPECT_EQ(*(*listed)[0].GetDict().FindString("purposeLabel"), "Kyoto March");
  EXPECT_EQ(*(*listed)[0].GetDict().FindInt("id"), 3);
  EXPECT_EQ(*(*listed)[1].GetDict().FindString("purposeId"), "conv-books");
  EXPECT_EQ(*(*listed)[1].GetDict().FindString("purposeLabel"),
            "November books");
  EXPECT_TRUE((*listed)[2].GetDict().FindBool("discarded").value_or(false));
  EXPECT_EQ(*(*listed)[2].GetDict().FindInt("id"), 9);

  kyoto.active = false;
  books.active = true;
  const PurposeTab open_tabs[] = {kyoto, books, rested};
  LooseFilingOffer ready;
  ready.available = true;
  const GURL open = OverviewDocumentUrl(base::span(open_tabs), ready);
  EXPECT_EQ(ParseOverviewFragment(open.ref()).kind, OverviewRequestKind::kOpen);
  const std::optional<base::DictValue> second =
      base::JSONReader::ReadDict(*OverviewSnapshotJson(open.ref()),
                                 base::JSON_PARSE_RFC);
  ASSERT_TRUE(second);
  EXPECT_EQ(*second->FindString("expanded"), "conv-books");
  EXPECT_TRUE(second->FindBool("fileLoose").value_or(false));
  EXPECT_EQ(*second->FindString("fileLooseReason"), "");
  const base::ListValue* still = second->FindList("tabs");
  ASSERT_TRUE(still);
  ASSERT_EQ(still->size(), 3u);
  EXPECT_EQ(*(*still)[0].GetDict().FindString("purposeId"), "conv-kyoto");
  EXPECT_EQ(*(*still)[1].GetDict().FindString("purposeId"), "conv-books");
  const base::ListValue* groups = second->FindList("groups");
  ASSERT_TRUE(groups);
  ASSERT_EQ(groups->size(), 3u);
  EXPECT_EQ(*(*groups)[1].GetDict().FindString("id"), "conv-books");
  EXPECT_EQ(*(*groups)[1].GetDict().FindString("label"), "November books");
  EXPECT_TRUE((*groups)[1].GetDict().FindBool("current").value_or(false));
  EXPECT_EQ(*(*groups)[2].GetDict().FindString("id"), "resting");
  EXPECT_EQ(*(*groups)[2].GetDict().FindString("label"), "Resting");
  EXPECT_EQ(*(*groups)[2].GetDict().FindString("kind"), "resting");
  EXPECT_EQ(second->FindString("ticket"), nullptr);
  EXPECT_EQ(second->FindList("askAcross"), nullptr);
}

TEST(PurposeStripTest, NamedGroupsUseTheSavedLabelAndKeepRestingLast) {
  PurposeTab kyoto = Tab(1, TabGroupPurposeKind::kThread, /*active=*/true);
  kyoto.purpose_id = "conv-kyoto";
  kyoto.purpose_label = "Kyoto \xC2\xB7 March";
  PurposeTab temple = Tab(2, TabGroupPurposeKind::kThread, /*active=*/false);
  temple.purpose_id = "conv-kyoto";
  temple.purpose_label = "Kyoto \xC2\xB7 March";
  PurposeTab loose = Tab(3, TabGroupPurposeKind::kLoose, /*active=*/false);
  loose.purpose_id = "loose";
  loose.purpose_label = "Loose";
  PurposeTab resting =
      Tab(4, TabGroupPurposeKind::kLesson, /*active=*/false, /*pinned=*/false,
          /*discarded=*/true);
  resting.purpose_id = "lesson-1";
  resting.purpose_label = "Budget alerts";

  const PurposeTab tabs[] = {kyoto, temple, loose, resting};
  const PurposeStripLayout layout = LayoutPurposeStrip(base::span(tabs));
  ASSERT_EQ(layout.groups.size(), 3u);
  EXPECT_EQ(layout.groups[0].label, "Kyoto \xC2\xB7 March");
  EXPECT_EQ(layout.groups[0].count, 2);
  EXPECT_TRUE(layout.groups[0].current);
  EXPECT_EQ(layout.groups[0].session_ids, (std::vector<int32_t>{1, 2}));
  EXPECT_EQ(layout.groups[1].id, "loose");
  EXPECT_EQ(layout.groups[1].label, "Loose");
  EXPECT_EQ(layout.groups[1].count, 1);
  EXPECT_FALSE(layout.groups[1].current);
  EXPECT_EQ(layout.groups[2].id, "resting");
  EXPECT_EQ(layout.groups[2].label, "Resting");
  EXPECT_EQ(layout.groups[2].count, 1);
  EXPECT_EQ(layout.visible_session_ids, (std::vector<int32_t>{1, 2}));
}

TEST(PurposeStripTest, SameStoredIdKeepsDifferentKindsApart) {
  PurposeTab thread = Tab(1, TabGroupPurposeKind::kThread, /*active=*/true);
  thread.purpose_id = "shared";
  thread.purpose_label = "Thread shared";
  PurposeTab task = Tab(2, TabGroupPurposeKind::kTask, /*active=*/false);
  task.purpose_id = "shared";
  task.purpose_label = "Task shared";
  const PurposeTab tabs[] = {thread, task};
  const PurposeStripLayout layout = LayoutPurposeStrip(base::span(tabs));
  EXPECT_TRUE(layout.IsExpanded(TabGroupPurposeKind::kThread, "shared"));
  EXPECT_FALSE(layout.IsExpanded(TabGroupPurposeKind::kTask, "shared"));
  ASSERT_EQ(layout.groups.size(), 2u);
  EXPECT_EQ(layout.groups[0].kind, PurposeChipKind::kThread);
  EXPECT_EQ(layout.groups[0].id, "shared");
  EXPECT_EQ(layout.groups[0].label, "Thread shared");
  EXPECT_TRUE(layout.groups[0].current);
  EXPECT_EQ(layout.groups[0].session_ids, (std::vector<int32_t>{1}));
  EXPECT_EQ(layout.groups[1].kind, PurposeChipKind::kTask);
  EXPECT_EQ(layout.groups[1].id, "shared");
  EXPECT_EQ(layout.groups[1].label, "Task shared");
  EXPECT_FALSE(layout.groups[1].current);
  EXPECT_EQ(layout.groups[1].session_ids, (std::vector<int32_t>{2}));
  EXPECT_EQ(layout.visible_session_ids, (std::vector<int32_t>{1}));
  ASSERT_EQ(layout.chips.size(), 1u);
  EXPECT_EQ(layout.chips[0].kind, PurposeChipKind::kTask);
  EXPECT_EQ(layout.chips[0].count, 1);
}

TEST(PurposeStripTest, LivePurposeIdRestingStaysCurrent) {
  PurposeTab live = Tab(1, TabGroupPurposeKind::kThread, /*active=*/true);
  live.purpose_id = "resting";
  live.purpose_label = "Resting thread";
  PurposeTab discarded =
      Tab(2, TabGroupPurposeKind::kLesson, /*active=*/false, /*pinned=*/false,
          /*discarded=*/true);
  discarded.purpose_id = "lesson-1";
  discarded.purpose_label = "Budget alerts";
  const PurposeTab tabs[] = {live, discarded};
  const PurposeStripLayout layout = LayoutPurposeStrip(base::span(tabs));
  EXPECT_EQ(layout.expanded_purpose_id, "resting");
  EXPECT_EQ(layout.current_group_id, "resting");
  EXPECT_TRUE(layout.IsExpanded(TabGroupPurposeKind::kThread, "resting"));
  ASSERT_EQ(layout.groups.size(), 2u);
  EXPECT_EQ(layout.groups[0].kind, PurposeChipKind::kThread);
  EXPECT_EQ(layout.groups[0].id, "resting");
  EXPECT_EQ(layout.groups[0].label, "Resting thread");
  EXPECT_TRUE(layout.groups[0].current);
  EXPECT_EQ(layout.groups[0].session_ids, (std::vector<int32_t>{1}));
  EXPECT_EQ(layout.groups[1].kind, PurposeChipKind::kResting);
  EXPECT_EQ(layout.groups[1].id, "resting");
  EXPECT_EQ(layout.groups[1].label, "Resting");
  EXPECT_FALSE(layout.groups[1].current);
  EXPECT_EQ(layout.visible_session_ids, (std::vector<int32_t>{1}));
}

TEST(PurposeStripTest, DiscardedActiveTabMakesRestingCurrent) {
  PurposeTab live = Tab(1, TabGroupPurposeKind::kThread, /*active=*/false);
  live.purpose_id = "conv-kyoto";
  live.purpose_label = "Kyoto March";
  PurposeTab resting =
      Tab(2, TabGroupPurposeKind::kThread, /*active=*/true, /*pinned=*/false,
          /*discarded=*/true);
  resting.purpose_id = "conv-kyoto";
  resting.purpose_label = "Kyoto March";
  const PurposeTab tabs[] = {live, resting};
  const PurposeStripLayout layout = LayoutPurposeStrip(base::span(tabs));
  EXPECT_EQ(layout.expanded_purpose_id, "conv-kyoto");
  EXPECT_EQ(layout.current_group_id, "resting");
  ASSERT_EQ(layout.groups.size(), 2u);
  EXPECT_FALSE(layout.groups[0].current);
  EXPECT_EQ(layout.groups[0].count, 1);
  EXPECT_TRUE(layout.groups[1].current);
  EXPECT_EQ(layout.groups[1].label, "Resting");
  EXPECT_EQ(layout.visible_session_ids, (std::vector<int32_t>{2}));
}

TEST(PurposeStripTest, OnlyThreadTaskLessonAreAskable) {
  EXPECT_EQ(AskablePurposeKind(PurposeChipKind::kThread),
            TabGroupPurposeKind::kThread);
  EXPECT_EQ(AskablePurposeKind(PurposeChipKind::kTask),
            TabGroupPurposeKind::kTask);
  EXPECT_EQ(AskablePurposeKind(PurposeChipKind::kLesson),
            TabGroupPurposeKind::kLesson);
  EXPECT_EQ(AskablePurposeKind(PurposeChipKind::kLoose), std::nullopt);
  EXPECT_EQ(AskablePurposeKind(PurposeChipKind::kResting), std::nullopt);
}

TEST(PurposeStripTest, SnapshotListsAskAcrossGrantsWithTickets) {
  PurposeTab kyoto = Tab(1, TabGroupPurposeKind::kThread, /*active=*/true);
  kyoto.purpose_id = "conv-kyoto";
  PurposeTab temple = Tab(2, TabGroupPurposeKind::kThread, /*active=*/false);
  temple.purpose_id = "conv-kyoto";
  const PurposeTab tabs[] = {
      kyoto, temple,
      Tab(3, TabGroupPurposeKind::kLoose, /*active=*/false),
  };

  AskAcrossGrant grant;
  grant.kind = TabGroupPurposeKind::kThread;
  grant.purpose_id = "conv-kyoto";
  grant.session_ids = {1, 2};
  grant.ticket = std::string(AskAcrossTicketStore::kTicketLength, 'a');
  const AskAcrossGrant grants[] = {grant};

  const GURL url =
      OverviewDocumentUrl(base::span(tabs), {}, base::span(grants));
  const std::optional<base::DictValue> parsed =
      base::JSONReader::ReadDict(*OverviewSnapshotJson(url.ref()),
                                 base::JSON_PARSE_RFC);
  ASSERT_TRUE(parsed);
  const base::ListValue* listed = parsed->FindList("askAcross");
  ASSERT_TRUE(listed);
  ASSERT_EQ(listed->size(), 1u);
  const base::DictValue& item = (*listed)[0].GetDict();
  EXPECT_EQ(*item.FindString("kind"), "thread");
  EXPECT_EQ(*item.FindString("purposeId"), "conv-kyoto");
  EXPECT_EQ(*item.FindString("ticket"), std::string(32, 'a'));
  const base::ListValue* ids = item.FindList("tabIds");
  ASSERT_TRUE(ids);
  ASSERT_EQ(ids->size(), 2u);
  EXPECT_EQ(ids->front().GetInt(), 1);
  EXPECT_EQ(ids->back().GetInt(), 2);
  // The Loose group is serialized as a rail group but grants nothing.
  const base::ListValue* groups = parsed->FindList("groups");
  ASSERT_TRUE(groups);
  EXPECT_EQ(groups->size(), 2u);
}

TEST(PurposeStripTest, AskAcrossFragmentParsesOnlyWellFormedTickets) {
  const OverviewRequest ask =
      ParseOverviewFragment("ask-across:0123456789abcdef0123456789abcdef");
  EXPECT_EQ(ask.kind, OverviewRequestKind::kAskAcross);
  EXPECT_EQ(ask.ticket, "0123456789abcdef0123456789abcdef");

  // Wrong length, uppercase and non-hex characters are ignored. A malformed
  // presentation must not become an action the host would act on.
  EXPECT_EQ(ParseOverviewFragment("ask-across:abc").kind,
            OverviewRequestKind::kIgnore);
  EXPECT_EQ(
      ParseOverviewFragment("ask-across:0123456789ABCDEF0123456789abcdef")
          .kind,
      OverviewRequestKind::kIgnore);
  EXPECT_EQ(
      ParseOverviewFragment("ask-across:0123456789abcdef0123456789abcdeg")
          .kind,
      OverviewRequestKind::kIgnore);
  EXPECT_EQ(ParseOverviewFragment("ask-across:").kind,
            OverviewRequestKind::kIgnore);
  // The snapshot prefix still opens, and action fragments are unchanged.
  EXPECT_EQ(ParseOverviewFragment("snapshot={}").kind,
            OverviewRequestKind::kOpen);
  EXPECT_EQ(ParseOverviewFragment("close").kind, OverviewRequestKind::kClose);
}

TEST(PurposeStripTest, AskAcrossTicketsAreSingleUseAndWindowBound) {
  AskAcrossTicketStore store;
  const base::TimeTicks now = base::TimeTicks::Now();
  int window_a = 0;
  int window_b = 0;
  int profile_a = 0;
  int profile_b = 0;
  const std::vector<AskAcrossMember> members = {{7, 70}, {8, 80}};

  const std::string ticket = store.Mint(&window_a, &profile_a,
                                        TabGroupPurposeKind::kThread, "conv-1",
                                        members, now);
  ASSERT_EQ(ticket.size(), AskAcrossTicketStore::kTicketLength);
  EXPECT_EQ(store.outstanding_for_testing(), 1u);

  // A different window or profile burns the ticket without handing it back.
  AskAcrossTicketEntry wrong;
  EXPECT_FALSE(store.Consume(ticket, &window_b, &profile_a, now, wrong));
  EXPECT_EQ(store.outstanding_for_testing(), 0u);
  EXPECT_FALSE(store.Consume(ticket, &window_a, &profile_a, now, wrong));

  const std::string second = store.Mint(&window_a, &profile_a,
                                        TabGroupPurposeKind::kTask, "task-1",
                                        members, now);
  AskAcrossTicketEntry entry;
  EXPECT_TRUE(store.Consume(second, &window_a, &profile_a, now, entry));
  EXPECT_EQ(entry.kind, TabGroupPurposeKind::kTask);
  EXPECT_EQ(entry.purpose_id, "task-1");
  EXPECT_EQ(entry.ticket, second);
  ASSERT_EQ(entry.members.size(), 2u);
  EXPECT_EQ(entry.members[0].session_id, 7);
  EXPECT_EQ(entry.members[0].navigation_id, 70);
  // Consumed: no retry, and a different profile does not resurrect it.
  AskAcrossTicketEntry retry;
  EXPECT_FALSE(store.Consume(second, &window_a, &profile_a, now, retry));
  EXPECT_FALSE(store.Consume(second, &window_a, &profile_b, now, retry));
}

TEST(PurposeStripTest, AskAcrossTicketsExpireAndRevokeWithTheWindow) {
  AskAcrossTicketStore store;
  const base::TimeTicks now = base::TimeTicks::Now();
  int window_a = 0;
  int window_b = 0;
  int profile_a = 0;
  const std::vector<AskAcrossMember> members = {{7, 70}};

  const std::string aged = store.Mint(&window_a, &profile_a,
                                      TabGroupPurposeKind::kLesson, "lesson-1",
                                      members, now);
  const std::string fresh = store.Mint(&window_b, &profile_a,
                                       TabGroupPurposeKind::kLesson, "lesson-2",
                                       members, now + base::Minutes(1));
  // Past the lifetime the ticket is purged, not consumed.
  AskAcrossTicketEntry entry;
  EXPECT_FALSE(store.Consume(aged, &window_a, &profile_a,
                             now + AskAcrossTicketStore::kLifetime +
                                 base::Seconds(1),
                             entry));
  // The purge also drops `aged` from the outstanding count.
  EXPECT_EQ(store.outstanding_for_testing(), 1u);
  EXPECT_TRUE(store.Consume(fresh, &window_b, &profile_a,
                            now + AskAcrossTicketStore::kLifetime, entry));

  const std::string revoked = store.Mint(&window_b, &profile_a,
                                         TabGroupPurposeKind::kLesson,
                                         "lesson-3", members, now);
  ASSERT_FALSE(revoked.empty());
  store.RevokeWindow(&window_b);
  EXPECT_EQ(store.outstanding_for_testing(), 0u);
  AskAcrossTicketEntry gone;
  EXPECT_FALSE(store.Consume(revoked, &window_b, &profile_a, now, gone));
}

TEST(PurposeStripTest, AskAcrossMintRefusesPastTheOutstandingCap) {
  AskAcrossTicketStore store;
  const base::TimeTicks now = base::TimeTicks::Now();
  int window_a = 0;
  int profile_a = 0;
  const std::vector<AskAcrossMember> members = {{7, 70}};
  for (size_t i = 0; i < AskAcrossTicketStore::kMaxOutstanding; ++i) {
    EXPECT_FALSE(store.Mint(&window_a, &profile_a, TabGroupPurposeKind::kTask,
                            "task-" + std::to_string(i), members, now)
                     .empty());
  }
  EXPECT_EQ(store.outstanding_for_testing(),
            AskAcrossTicketStore::kMaxOutstanding);
  EXPECT_TRUE(store.Mint(&window_a, &profile_a, TabGroupPurposeKind::kTask,
                         "task-overflow", members, now)
                  .empty());
  // Minting with no members is always refused.
  EXPECT_TRUE(store.Mint(&window_a, &profile_a, TabGroupPurposeKind::kTask,
                         "task-empty", {}, now)
                  .empty());
}

TEST(PurposeStripTest, AskAcrossMintRefusesPastTheMemberCap) {
  AskAcrossTicketStore store;
  const base::TimeTicks now = base::TimeTicks::Now();
  int window_a = 0;
  int profile_a = 0;
  std::vector<AskAcrossMember> members;
  for (size_t i = 0; i < AskAcrossTicketStore::kMaxMembers; ++i) {
    members.push_back({static_cast<int32_t>(i + 1),
                       static_cast<int64_t>((i + 1) * 10)});
  }
  // Exactly kMaxMembers mints, and the recorded set comes back intact.
  const std::string ticket =
      store.Mint(&window_a, &profile_a, TabGroupPurposeKind::kThread,
                 "thread-full", members, now);
  ASSERT_EQ(ticket.size(), AskAcrossTicketStore::kTicketLength);
  AskAcrossTicketEntry entry;
  ASSERT_TRUE(store.Consume(ticket, &window_a, &profile_a, now, entry));
  ASSERT_EQ(entry.members.size(), members.size());
  for (size_t i = 0; i < members.size(); ++i) {
    EXPECT_EQ(entry.members[i].session_id, members[i].session_id);
    EXPECT_EQ(entry.members[i].navigation_id, members[i].navigation_id);
  }
  // One more member than the cap refuses and records nothing.
  members.push_back({100, 1000});
  EXPECT_TRUE(store.Mint(&window_a, &profile_a, TabGroupPurposeKind::kThread,
                         "thread-over", members, now)
                  .empty());
  EXPECT_EQ(store.outstanding_for_testing(), 0u);
}

TEST(PurposeStripTest, CleanAskAcrossMemberUrlStripsQueryAndFragmentOnly) {
  EXPECT_EQ("https://example.com/billing",
            CleanAskAcrossMemberUrl(
                GURL("https://example.com/billing?month=nov#total"))
                .spec());
  EXPECT_EQ("http://localhost:8080/page",
            CleanAskAcrossMemberUrl(GURL("http://localhost:8080/page?q=1"))
                .spec());
  EXPECT_TRUE(CleanAskAcrossMemberUrl(
                  GURL("https://user:secret@example.com/billing"))
                  .is_empty());
  EXPECT_TRUE(
      CleanAskAcrossMemberUrl(GURL("chrome://settings")).is_empty());
  EXPECT_TRUE(CleanAskAcrossMemberUrl(GURL("javascript:alert(1)")).is_empty());
  EXPECT_TRUE(CleanAskAcrossMemberUrl(GURL()).is_empty());
}

TEST(PurposeStripTest, AskAcrossMembershipCurrentAcceptsUnchangedGroup) {
  PurposeTab kyoto = Tab(1, TabGroupPurposeKind::kThread, /*active=*/true);
  kyoto.purpose_id = "conv-kyoto";
  PurposeTab temple = Tab(2, TabGroupPurposeKind::kThread, /*active=*/false);
  temple.purpose_id = "conv-kyoto";
  const PurposeTab tabs[] = {kyoto, temple};

  AskAcrossTicketEntry entry;
  entry.kind = TabGroupPurposeKind::kThread;
  entry.purpose_id = "conv-kyoto";
  entry.members = {{1, 70}, {2, 80}};
  EXPECT_TRUE(AskAcrossMembershipCurrent(entry, base::span(tabs)));
}

TEST(PurposeStripTest,
     AskAcrossMembershipCurrentRejectsSameDocumentReassignment) {
  // The reassigned tab never navigated, so the recorded navigation ids stay
  // valid; only the purpose record moved it to another group. The old grant
  // must not keep validating it.
  PurposeTab kyoto = Tab(1, TabGroupPurposeKind::kThread, /*active=*/true);
  kyoto.purpose_id = "conv-kyoto";
  PurposeTab temple = Tab(2, TabGroupPurposeKind::kThread, /*active=*/false);
  temple.purpose_id = "conv-osaka";
  const PurposeTab tabs[] = {kyoto, temple};

  AskAcrossTicketEntry entry;
  entry.kind = TabGroupPurposeKind::kThread;
  entry.purpose_id = "conv-kyoto";
  entry.members = {{1, 70}, {2, 80}};
  EXPECT_FALSE(AskAcrossMembershipCurrent(entry, base::span(tabs)));
}

TEST(PurposeStripTest, AskAcrossMembershipCurrentRejectsAddedMember) {
  PurposeTab kyoto = Tab(1, TabGroupPurposeKind::kThread, /*active=*/true);
  kyoto.purpose_id = "conv-kyoto";
  PurposeTab temple = Tab(2, TabGroupPurposeKind::kThread, /*active=*/false);
  temple.purpose_id = "conv-kyoto";
  // A third tab joined the purpose after minting, without any navigation.
  PurposeTab joined = Tab(3, TabGroupPurposeKind::kThread, /*active=*/false);
  joined.purpose_id = "conv-kyoto";
  const PurposeTab tabs[] = {kyoto, temple, joined};

  AskAcrossTicketEntry entry;
  entry.kind = TabGroupPurposeKind::kThread;
  entry.purpose_id = "conv-kyoto";
  entry.members = {{1, 70}, {2, 80}};
  EXPECT_FALSE(AskAcrossMembershipCurrent(entry, base::span(tabs)));
}

}  // namespace
}  // namespace magican::purposes
