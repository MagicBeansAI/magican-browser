// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/lane_registry.h"

#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "testing/gtest/include/gtest/gtest.h"

// Ports of the ownership tests in magicutor/src/server/cdp_proxy.rs
// (spec §2.3). Rust test names are given per test.
namespace magican::automation {
namespace {

using Tabs = std::vector<TabKey>;

// seed_owned_tabs_is_idempotent
TEST(MagicanLaneRegistryTest, OwnIsIdempotent) {
  LaneRegistry registry;
  registry.Own("a", 1);
  registry.Own("a", 1);
  registry.Own("a", 2);
  EXPECT_EQ(Tabs({1, 2}), registry.OwnedTabs("a"));
}

// check_tab_ownership_rejects_when_owned_set_empty_pre_bootstrap
TEST(MagicanLaneRegistryTest, EmptyOwnedSetFailsClosed) {
  LaneRegistry registry;
  EXPECT_FALSE(registry.IsOwned("a", 1));
  registry.AddConnection("a");
  EXPECT_FALSE(registry.IsOwned("a", 1));
}

// owned_tabs_isolates_threads,
// check_tab_ownership_isolates_owned_sets_across_threads
TEST(MagicanLaneRegistryTest, LanesAreIsolated) {
  LaneRegistry registry;
  registry.Own("a", 1);
  registry.Own("b", 2);
  EXPECT_TRUE(registry.IsOwned("a", 1));
  EXPECT_FALSE(registry.IsOwned("a", 2));
  EXPECT_FALSE(registry.IsOwned("b", 1));
  // A tab belongs to one lane at most.
  registry.Own("b", 1);
  EXPECT_FALSE(registry.IsOwned("b", 1));
}

// claim_owned_tab_if_chained_claims_when_opener_is_owned
TEST(MagicanLaneRegistryTest, PopupOfOwnedTabIsClaimed) {
  LaneRegistry registry;
  registry.Own("a", 1);
  EXPECT_EQ("a", registry.ClaimPopup(/*opener=*/1, /*popup=*/5));
  EXPECT_TRUE(registry.IsOwned("a", 5));
  // A popup of a popup chains too.
  EXPECT_EQ("a", registry.ClaimPopup(5, 6));
  EXPECT_EQ(Control::kAgent, registry.GetControl(6));
}

// claim_owned_tab_if_chained_ignores_unrelated_opener
TEST(MagicanLaneRegistryTest, PopupOfUnownedTabStaysUnowned) {
  LaneRegistry registry;
  registry.Own("a", 1);
  EXPECT_FALSE(registry.ClaimPopup(/*opener=*/9, /*popup=*/5));
  EXPECT_FALSE(registry.LaneOf(5));
}

// enumeration_never_claims_a_user_tab_from_window_membership: the registry
// has no notion of windows, so a user tab is only owned if claimed.
TEST(MagicanLaneRegistryTest, UserTabIsNeverOwnedImplicitly) {
  LaneRegistry registry;
  registry.Own("a", 1);
  EXPECT_FALSE(registry.LaneOf(2));
  EXPECT_FALSE(registry.GetControl(2));
}

// drop_owned_tab_removes_entry_and_is_idempotent,
// update_owned_tabs_from_event_keeps_detached_tabs_until_destroyed
TEST(MagicanLaneRegistryTest, DropTabEndsOwnershipAndIsIdempotent) {
  LaneRegistry registry;
  registry.Own("a", 1);
  registry.Own("a", 2);
  registry.DropTab(1);
  registry.DropTab(1);
  EXPECT_EQ(Tabs({2}), registry.OwnedTabs("a"));
}

TEST(MagicanLaneRegistryTest, BoundTabIsOwnedAndControlCanChange) {
  LaneRegistry registry;
  registry.Bind("a", 7);
  EXPECT_TRUE(registry.IsOwned("a", 7));
  EXPECT_EQ(7, registry.BoundTab("a"));
  EXPECT_EQ(Control::kAgent, registry.GetControl(7));
  registry.SetControl(7, Control::kUser);
  EXPECT_EQ(Control::kUser, registry.GetControl(7));
}

TEST(MagicanLaneRegistryTest, SetControlIgnoresUnownedTabs) {
  LaneRegistry registry;
  registry.SetControl(3, Control::kAgent);
  EXPECT_FALSE(registry.GetControl(3));
}

// cdp_clear_thread: created tabs close, the bound owner tab stays.
TEST(MagicanLaneRegistryTest, CloseLaneKeepsBoundTab) {
  LaneRegistry registry;
  registry.Bind("a", 7);
  registry.Own("a", 8);
  registry.Own("a", 9);
  LaneRegistry::CloseResult result = registry.CloseLane("a", false);
  EXPECT_EQ(7, result.bound_tab);
  EXPECT_EQ(Tabs({8, 9}), result.to_close);
  EXPECT_EQ(Tabs({7, 8, 9}), result.owned);
  // The bound tab leaves the lane; tabs being closed stay until they die.
  EXPECT_FALSE(registry.IsOwned("a", 7));
  EXPECT_FALSE(registry.GetControl(7));
  EXPECT_EQ(Tabs({8, 9}), registry.OwnedTabs("a"));
  registry.DropTab(8);
  registry.DropTab(9);
  EXPECT_TRUE(registry.OwnedTabs("a").empty());
}

// O10: a close that did not happen can be retried.
TEST(MagicanLaneRegistryTest, CloseLaneCanBeRetriedForSurvivingTabs) {
  LaneRegistry registry;
  registry.Own("a", 8);
  EXPECT_EQ(Tabs({8}), registry.CloseLane("a", false).to_close);
  // The tab survived (the page cancelled the close): a second close finds it.
  EXPECT_EQ(Tabs({8}), registry.CloseLane("a", false).to_close);
}

TEST(MagicanLaneRegistryTest, CloseLaneWithKeepTabsClosesNothing) {
  LaneRegistry registry;
  registry.Own("a", 8);
  LaneRegistry::CloseResult result = registry.CloseLane("a", true);
  EXPECT_TRUE(result.to_close.empty());
  EXPECT_EQ(Tabs({8}), result.owned);
  EXPECT_FALSE(registry.LaneOf(8));
}

TEST(MagicanLaneRegistryTest, ConnectionsAreCountedPerLane) {
  LaneRegistry registry;
  registry.AddConnection("a");
  registry.AddConnection("a");
  registry.Own("a", 1);
  EXPECT_EQ(1, registry.RemoveConnection("a"));
  EXPECT_EQ(0, registry.RemoveConnection("a"));
  // Ownership outlives the connections: only CloseLane or tab death ends it.
  EXPECT_TRUE(registry.IsOwned("a", 1));
  EXPECT_EQ(0, registry.LiveConnections("b"));
}

// G3: a popup the user opens from a tab they hold is not the agent's.
TEST(MagicanLaneRegistryTest, PopupInheritsTheOpenersControl) {
  LaneRegistry registry;
  registry.Own("a", 1);
  registry.SetControl(1, Control::kUser);
  EXPECT_EQ("a", registry.ClaimPopup(1, 5));
  EXPECT_EQ(Control::kUser, registry.GetControl(5));
}

// G3: closing a lane leaves the tabs the user holds open.
TEST(MagicanLaneRegistryTest, CloseLaneLeavesUserHeldTabsOpen) {
  LaneRegistry registry;
  registry.Own("a", 8);
  registry.Own("a", 9);
  registry.SetControl(9, Control::kUser);
  LaneRegistry::CloseResult result = registry.CloseLane("a", false);
  EXPECT_EQ(Tabs({8}), result.to_close);
  EXPECT_EQ(Tabs({8, 9}), result.owned);
}

// hunt-X1-cdp-policy: binding one tab to two runs must not let both drive it.
TEST(MagicanLaneRegistryTest, BindingIsExclusive) {
  LaneRegistry registry;
  EXPECT_TRUE(registry.Bind("a", 7));
  EXPECT_FALSE(registry.Bind("b", 7));
  EXPECT_FALSE(registry.Own("b", 7));
  EXPECT_TRUE(registry.IsOwned("a", 7));
  EXPECT_FALSE(registry.IsOwned("b", 7));
  EXPECT_FALSE(registry.BoundTab("b"));
  // Rebinding within the same lane is fine.
  EXPECT_TRUE(registry.Bind("a", 7));
}

// Lane authority C: a granted lane admits only its token.
TEST(MagicanLaneRegistryTest, GrantedLaneNeedsItsToken) {
  LaneRegistry registry;
  // The token flip (P1 exit G2): an ungranted lane admits nobody.
  EXPECT_EQ(LaneAdmission::kRefused, registry.AdmitLane("a", nullptr));
  const std::string token = registry.GrantLane("a");
  EXPECT_EQ(64u, token.size());
  // Idempotent: clients holding the first token keep working.
  EXPECT_EQ(token, registry.GrantLane("a"));
  EXPECT_EQ(LaneAdmission::kTokenValid, registry.AdmitLane("a", &token));
  EXPECT_EQ(LaneAdmission::kRefused, registry.AdmitLane("a", nullptr));
  const std::string wrong(64, '0');
  EXPECT_EQ(LaneAdmission::kRefused, registry.AdmitLane("a", &wrong));
  // Another lane's token does not open this one, and a token for a lane
  // nobody granted is refused rather than ignored.
  const std::string other = registry.GrantLane("b");
  EXPECT_NE(token, other);
  EXPECT_EQ(LaneAdmission::kRefused, registry.AdmitLane("a", &other));
  EXPECT_EQ(LaneAdmission::kRefused, registry.AdmitLane("c", &token));
}

TEST(MagicanLaneRegistryTest, RevokedLaneStaysClosedUntilGrantedAgain) {
  LaneRegistry registry;
  const std::string token = registry.GrantLane("a");
  EXPECT_TRUE(registry.RevokeLane("a"));
  EXPECT_EQ(LaneAdmission::kRefused, registry.AdmitLane("a", &token));
  // Revocation does not fall back to the ungranted, claim-only state.
  EXPECT_EQ(LaneAdmission::kRefused, registry.AdmitLane("a", nullptr));
  EXPECT_FALSE(registry.RevokeLane("a"));
  const std::string fresh = registry.GrantLane("a");
  EXPECT_NE(token, fresh);
  EXPECT_EQ(LaneAdmission::kTokenValid, registry.AdmitLane("a", &fresh));
  EXPECT_EQ(LaneAdmission::kRefused, registry.AdmitLane("a", &token));
}

// A second grant of a live token keeps the generation. Revoke moves it,
// and only when a token was actually dropped. The next grant moves it
// again, so a fill of the first grant cannot match.
TEST(MagicanLaneRegistryTest, GrantGenerationMovesOnANewGrantAndARevoke) {
  LaneRegistry registry;
  EXPECT_EQ(uint64_t{0}, registry.GrantGeneration("a"));
  registry.GrantLane("a");
  EXPECT_EQ(uint64_t{1}, registry.GrantGeneration("a"));
  registry.GrantLane("a");
  EXPECT_EQ(uint64_t{1}, registry.GrantGeneration("a"));
  EXPECT_FALSE(registry.RevokeLane("never"));
  EXPECT_EQ(uint64_t{0}, registry.GrantGeneration("never"));
  EXPECT_TRUE(registry.RevokeLane("a"));
  EXPECT_EQ(uint64_t{2}, registry.GrantGeneration("a"));
  EXPECT_FALSE(registry.RevokeLane("a"));
  EXPECT_EQ(uint64_t{2}, registry.GrantGeneration("a"));
  registry.GrantLane("a");
  EXPECT_EQ(uint64_t{3}, registry.GrantGeneration("a"));
}

TEST(MagicanLaneRegistryTest, PopupTargetIdIsTheOneClaimed) {
  LaneRegistry registry;
  registry.Own("a", 1);
  EXPECT_FALSE(registry.PopupTargetMatches(5, "T5"));
  EXPECT_EQ("a", registry.ClaimPopup(1, 5));
  EXPECT_FALSE(registry.PopupTargetMatches(5, "T5"));
  EXPECT_EQ("a", registry.ClaimPopup(1, 6, "T6"));
  EXPECT_TRUE(registry.PopupTargetMatches(6, "T6"));
  EXPECT_FALSE(registry.PopupTargetMatches(6, "T7"));
  EXPECT_FALSE(registry.PopupTargetMatches(6, ""));
  EXPECT_FALSE(registry.PopupTargetMatches(1, "T1"));
}

TEST(MagicanLaneRegistryTest, GrantsOutliveTheLanesTabs) {
  LaneRegistry registry;
  const std::string token = registry.GrantLane("a");
  registry.Own("a", 1);
  registry.DropTab(1);
  registry.CloseLane("a", false);
  EXPECT_EQ(LaneAdmission::kTokenValid, registry.AdmitLane("a", &token));
}

TEST(MagicanLaneRegistryTest, UnscopedGrantsAreSingleUseAndExpire) {
  LaneRegistry registry;
  const base::TimeTicks now = base::TimeTicks() + base::Hours(1);
  const std::string token = registry.GrantUnscoped(now);
  EXPECT_FALSE(registry.ConsumeUnscoped("nope", now));
  EXPECT_TRUE(registry.ConsumeUnscoped(token, now));
  EXPECT_FALSE(registry.ConsumeUnscoped(token, now));

  const std::string late = registry.GrantUnscoped(now);
  EXPECT_FALSE(registry.ConsumeUnscoped(
      late, now + LaneRegistry::kUnscopedGrantLifetime));
}

TEST(MagicanLaneRegistryTest, UnusedUnscopedGrantsAreBounded) {
  LaneRegistry registry;
  const base::TimeTicks now = base::TimeTicks() + base::Hours(1);
  const std::string first = registry.GrantUnscoped(now);
  for (size_t i = 0; i < LaneRegistry::kMaxUnscopedGrants; ++i) {
    registry.GrantUnscoped(now);
  }
  EXPECT_FALSE(registry.ConsumeUnscoped(first, now));
}

// Cookie scope B2: sites committed while owned stay with the lane.
TEST(MagicanLaneRegistryTest, SitesAreRecordedForOwnedTabsOnly) {
  LaneRegistry registry;
  registry.AddSite(1, "early.com");  // Not owned yet: ignored.
  registry.Own("a", 1);
  registry.AddSite(1, "example.com");
  registry.AddSite(1, "login.com");
  registry.AddSite(2, "stranger.com");  // No lane owns tab 2.
  EXPECT_EQ(std::set<std::string>({"example.com", "login.com"}),
            registry.SitesOf("a"));
  EXPECT_TRUE(registry.SitesOf("b").empty());
}

TEST(MagicanLaneRegistryTest, SitesOutliveNavigationButNotTheRun) {
  LaneRegistry registry;
  registry.AddConnection("a");
  registry.Own("a", 1);
  registry.AddSite(1, "example.com");
  // The tab goes; what it committed while owned still counts.
  registry.DropTab(1);
  EXPECT_EQ(std::set<std::string>({"example.com"}), registry.SitesOf("a"));
  registry.CloseLane("a", false);
  EXPECT_TRUE(registry.SitesOf("a").empty());
}

// Contract v1 §9.1: what the registry tells LaneStatusObservers, in order.
class RecordingStatusObserver : public LaneStatusObserver {
 public:
  void OnLaneStatusChanged(const LaneStatus& status) override {
    log.push_back(
        base::StrCat({"status ", status.lane, " ", status.execution_id}));
  }
  void OnLaneStatusCleared(const std::string& lane) override {
    log.push_back("cleared " + lane);
  }
  void OnLaneConnectionsChanged(const std::string& lane, int live) override {
    log.push_back(
        base::StrCat({"live ", lane, " ", base::NumberToString(live)}));
  }
  void OnTabLaneChanged(TabKey tab,
                        const std::optional<std::string>& lane) override {
    log.push_back(base::StrCat(
        {"tab ", base::NumberToString(tab), " ", lane.value_or("-")}));
  }

  std::vector<std::string> log;
};

LaneStatus StatusOf(const std::string& lane, const std::string& execution) {
  LaneStatus status;
  status.lane = lane;
  status.execution_id = execution;
  return status;
}

using Log = std::vector<std::string>;

TEST(MagicanLaneRegistryTest, ObserversHearOwnershipAndConnections) {
  LaneRegistry registry;
  RecordingStatusObserver observer;
  registry.observers().AddStatusObserver(&observer);
  registry.Own("a", 1);
  registry.Own("a", 1);  // Already owned: nothing new.
  EXPECT_FALSE(registry.Own("b", 1));
  registry.Bind("a", 2);
  registry.AddConnection("a");
  registry.RemoveConnection("a");
  registry.DropTab(1);
  registry.DropTab(7);  // Nobody's tab.
  EXPECT_EQ(Log({"tab 1 a", "tab 2 a", "live a 1", "live a 0", "tab 1 -"}),
            observer.log);
  registry.observers().RemoveStatusObserver(&observer);
}

TEST(MagicanLaneRegistryTest, PopupJoiningALaneIsReported) {
  LaneRegistry registry;
  registry.Own("a", 1);
  RecordingStatusObserver observer;
  registry.observers().AddStatusObserver(&observer);
  registry.ClaimPopup(1, 5);
  EXPECT_EQ(Log({"tab 5 a"}), observer.log);
  registry.observers().RemoveStatusObserver(&observer);
}

// Contract v1 §4.5 (amendments 2, 3): the registry never clears a pushed
// status; Magician's closeLane does, in the session.
TEST(MagicanLaneRegistryTest, CloseLaneKeepsStatus) {
  LaneRegistry registry;
  registry.Own("a", 1);
  registry.Own("a", 2);
  RecordingStatusObserver observer;
  registry.observers().AddStatusObserver(&observer);
  registry.observers().SetStatus(StatusOf("a", "e1"));

  // Both tabs are to be closed, so they stay in the lane until dropped.
  registry.CloseLane("a", /*keep_tabs=*/false);
  registry.DropTab(1);
  registry.DropTab(2);
  ASSERT_TRUE(registry.observers().GetStatus("a"));
  EXPECT_EQ("e1", registry.observers().GetStatus("a")->execution_id);
  EXPECT_EQ(Log({"status a e1", "tab 1 -", "tab 2 -"}), observer.log);
  registry.observers().RemoveStatusObserver(&observer);
}

TEST(MagicanLaneRegistryTest, CloseLaneKeepingTabsReleasesThemAtOnce) {
  LaneRegistry registry;
  registry.Own("a", 1);
  RecordingStatusObserver observer;
  registry.observers().AddStatusObserver(&observer);
  registry.CloseLane("a", /*keep_tabs=*/true);
  EXPECT_EQ(Log({"tab 1 -"}), observer.log);
  registry.observers().RemoveStatusObserver(&observer);
}

TEST(MagicanLaneRegistryTest, LastTabClosingKeepsStatus) {
  LaneRegistry registry;
  registry.Own("a", 1);
  RecordingStatusObserver observer;
  registry.observers().AddStatusObserver(&observer);
  registry.observers().SetStatus(StatusOf("a", "e1"));
  registry.DropTab(1);
  EXPECT_TRUE(registry.observers().GetStatus("a"));
  EXPECT_EQ(Log({"status a e1", "tab 1 -"}), observer.log);
  registry.observers().RemoveStatusObserver(&observer);
}

// Contract v1 §4.4 (amendment 4): every tab closeLane leaves open leaves the
// lane; only those it is still closing stay until dropped.
TEST(MagicanLaneRegistryTest, CloseLaneReleasesTheTabsItLeavesOpen) {
  LaneRegistry registry;
  registry.Bind("a", 1);
  registry.Own("a", 2);
  registry.Own("a", 3);
  registry.SetControl(3, Control::kUser);
  LaneRegistry::CloseResult closed = registry.CloseLane("a", false);
  EXPECT_EQ(Tabs({2}), closed.to_close);
  EXPECT_FALSE(registry.IsOwned("a", 1));
  EXPECT_FALSE(registry.IsOwned("a", 3));
  EXPECT_TRUE(registry.IsOwned("a", 2));

  registry.Own("b", 4);
  registry.CloseLane("b", /*keep_tabs=*/true);
  EXPECT_FALSE(registry.IsOwned("b", 4));
}

// Wire r3, M-1: a tab bound earlier in the run is the user's too; a second
// bindTab must not make closeLane close it.
TEST(MagicanLaneRegistryTest, CloseLaneSparesEveryBoundTab) {
  LaneRegistry registry;
  registry.Bind("a", 1);
  registry.Bind("a", 2);
  registry.Own("a", 3);
  LaneRegistry::CloseResult closed = registry.CloseLane("a", false);
  EXPECT_EQ(Tabs({3}), closed.to_close);
  EXPECT_FALSE(registry.IsOwned("a", 1));
  EXPECT_FALSE(registry.IsOwned("a", 2));
}

TEST(MagicanLaneRegistryTest, FillGrantPoolIsSeparateSingleUseAndBounded) {
  LaneRegistry registry;
  const base::TimeTicks now = base::TimeTicks() + base::Hours(1);
  EXPECT_TRUE(registry.GrantFill("missing", std::nullopt, now).empty());
  registry.GrantLane("a");
  EXPECT_TRUE(registry.GrantFill("missing", std::nullopt, now).empty());
  const std::string kept = registry.GrantFill("a", std::nullopt, now);
  EXPECT_TRUE(registry.ConsumeFill("a", kept, now));
  EXPECT_FALSE(registry.ConsumeFill("a", kept, now));

  registry.GrantLane("b");
  const std::string on_b = registry.GrantFill("b", std::nullopt, now);
  EXPECT_FALSE(registry.PeekFill("a", on_b, now));
  EXPECT_FALSE(registry.ConsumeFill("a", on_b, now));
  EXPECT_TRUE(registry.ConsumeFill("b", on_b, now));

  registry.Own("a", 1);
  const std::string viewer = registry.GrantFill("a", std::string("T1"), now);
  const std::optional<FillMatch> peeked = registry.PeekFill("a", viewer, now);
  ASSERT_TRUE(peeked);
  EXPECT_EQ(FillRole::kViewer, peeked->role);
  EXPECT_EQ("T1", peeked->target_id);
  EXPECT_TRUE(registry.PeekFill("a", viewer, now));
  EXPECT_TRUE(registry.ConsumeFill("a", viewer, now));
  EXPECT_FALSE(registry.ConsumeFill("a", viewer, now));

  const std::string expiring = registry.GrantFill("a", std::nullopt, now);
  EXPECT_TRUE(registry.ConsumeFill(
      "a", expiring,
      now + LaneRegistry::kFillGrantLifetime - base::Milliseconds(1)));
  const std::string expired = registry.GrantFill("a", std::nullopt, now);
  const base::TimeTicks at_expiry = now + LaneRegistry::kFillGrantLifetime;
  EXPECT_FALSE(registry.PeekFill("a", expired, at_expiry));
  EXPECT_FALSE(registry.ConsumeFill("a", expired, at_expiry));
  // Dead at the lifetime, still live a moment earlier. Spend it so the
  // cap check starts from an empty fill pool.
  EXPECT_TRUE(registry.ConsumeFill("a", expired, now));

  const std::string unscoped = registry.GrantUnscoped(now);
  const std::string oldest = registry.GrantFill("a", std::nullopt, now);
  std::string second;
  std::string newest;
  for (size_t i = 0; i < LaneRegistry::kMaxFillGrants; ++i) {
    newest = registry.GrantFill("a", std::nullopt, now);
    if (i == 0) {
      second = newest;
    }
  }
  // One past the cap drops only the oldest. The next one, and the newest,
  // stay. The unscoped pool is a different list.
  EXPECT_TRUE(registry.ConsumeUnscoped(unscoped, now));
  EXPECT_FALSE(registry.ConsumeFill("a", oldest, now));
  EXPECT_TRUE(registry.PeekFill("a", second, now));
  EXPECT_TRUE(registry.ConsumeFill("a", newest, now));

  const std::string fill_kept = registry.GrantFill("a", std::nullopt, now);
  for (size_t i = 0; i < LaneRegistry::kMaxUnscopedGrants; ++i) {
    registry.GrantUnscoped(now);
  }
  EXPECT_TRUE(registry.ConsumeFill("a", fill_kept, now));

  const std::string drop_a = registry.GrantFill("a", std::nullopt, now);
  const std::string drop_b = registry.GrantFill("b", std::nullopt, now);
  registry.DropFillGrants("a");
  EXPECT_FALSE(registry.ConsumeFill("a", drop_a, now));
  EXPECT_TRUE(registry.ConsumeFill("b", drop_b, now));
}

TEST(MagicanLaneRegistryTest, ViewerSeesOnlyAPopupOpenedAfterTheWatermark) {
  LaneRegistry registry;
  registry.Own("a", 1);
  EXPECT_EQ(uint64_t{0}, registry.PopupSequence());
  EXPECT_EQ("a", registry.ClaimPopup(/*opener=*/1, /*popup=*/2));
  const uint64_t at_hello = registry.PopupSequence();
  EXPECT_EQ(uint64_t{1}, at_hello);
  EXPECT_FALSE(registry.OpenedFrom(1, 2, at_hello));
  EXPECT_TRUE(registry.OpenedFrom(1, 2, uint64_t{0}));
  EXPECT_EQ("a", registry.ClaimPopup(2, 3));
  EXPECT_FALSE(registry.OpenedFrom(1, 3, at_hello));
  EXPECT_EQ("a", registry.ClaimPopup(1, 4));
  EXPECT_TRUE(registry.OpenedFrom(1, 4, at_hello));
  registry.Own("a", 9);
  EXPECT_FALSE(registry.OpenedFrom(1, 9, at_hello));
  EXPECT_TRUE(registry.OpenedFrom(1, 1, at_hello));
  EXPECT_FALSE(registry.ClaimPopup(/*opener=*/8, /*popup=*/7));
  EXPECT_FALSE(registry.OpenedFrom(1, 7, at_hello));
  registry.DropTab(4);
  EXPECT_FALSE(registry.OpenedFrom(1, 4, at_hello));

  // Eight edges from the root stay visible. A ninth fails closed.
  TabKey opener = 1;
  for (TabKey popup = 10; popup <= 18; ++popup) {
    EXPECT_EQ("a", registry.ClaimPopup(opener, popup));
    opener = popup;
  }
  EXPECT_TRUE(registry.OpenedFrom(1, 17, at_hello));
  EXPECT_FALSE(registry.OpenedFrom(1, 18, at_hello));
  registry.DropTab(10);
  EXPECT_FALSE(registry.OpenedFrom(1, 11, at_hello));
}

// A contents replacement drops the edges under that opener. The opener's
// own edge keeps the target id it was claimed with. A popup observed
// before hello keeps that earlier sequence.
TEST(MagicanLaneRegistryTest, ReplacedOpenerDropsTheEdgesBeneathIt) {
  LaneRegistry registry;
  registry.Own("a", 1);
  EXPECT_EQ("a", registry.ClaimPopup(1, 4, "T4", "T1"));
  EXPECT_EQ("a", registry.ClaimPopup(4, 5, "T5", "T4"));
  EXPECT_EQ("a", registry.ClaimPopup(5, 6, "T6", "T5"));
  EXPECT_TRUE(registry.OpenedFrom(1, 6, uint64_t{0}));
  registry.DropPopupEdgesBeneath(4);
  EXPECT_TRUE(registry.OpenedFrom(1, 4, uint64_t{0}));
  EXPECT_TRUE(registry.PopupTargetMatches(4, "T4"));
  EXPECT_FALSE(registry.PopupTargetMatches(4, "T4b"));
  EXPECT_FALSE(registry.OpenedFrom(1, 5, uint64_t{0}));
  EXPECT_FALSE(registry.OpenedFrom(1, 6, uint64_t{0}));
  // A later claim is a new edge. The handle walk still reaches the root.
  EXPECT_EQ("a", registry.ClaimPopup(4, 7, "T7", "T4b"));
  EXPECT_TRUE(registry.OpenedFrom(1, 7, uint64_t{0}));

  const uint64_t early = registry.ReservePopupSequence();
  const uint64_t at_hello = registry.PopupSequence();
  EXPECT_EQ(early, at_hello);
  EXPECT_EQ("a", registry.ClaimPopup(1, 8, "T8", "T1", early));
  EXPECT_FALSE(registry.OpenedFrom(1, 8, at_hello));
  const uint64_t later = registry.ReservePopupSequence();
  EXPECT_GT(later, at_hello);
  EXPECT_EQ("a", registry.ClaimPopup(1, 9, "T9", "T1", later));
  EXPECT_TRUE(registry.OpenedFrom(1, 9, at_hello));
}

// Contract v1.3: a promoted tab-less target keeps its lane under the tab's
// key, with its control, opener edges and observers told in order.
TEST(MagicanLaneRegistryTest, RekeyMovesATablessTargetToItsTab) {
  LaneRegistry registry;
  registry.GrantLane("a");
  registry.Own("a", -1);
  ASSERT_TRUE(registry.ClaimPopup(-1, -2, "popup", "opener"));
  registry.SetControl(-1, Control::kUser);
  registry.AddSite(-1, "example.com");
  RecordingStatusObserver observer;
  registry.observers().AddStatusObserver(&observer);

  EXPECT_TRUE(registry.Rekey(-1, 5));
  EXPECT_FALSE(registry.IsOwned("a", -1));
  EXPECT_TRUE(registry.IsOwned("a", 5));
  EXPECT_EQ(Control::kUser, registry.GetControl(5));
  EXPECT_EQ(std::nullopt, registry.GetControl(-1));
  // The popup's opener edge now names the tab.
  EXPECT_EQ(5, registry.PopupOpener(-2));
  EXPECT_TRUE(registry.OpenedFrom(5, -2, 0));
  // Sites belong to the lane, not the key.
  EXPECT_EQ(std::set<std::string>({"example.com"}), registry.SitesOf("a"));
  EXPECT_EQ(Log({"tab -1 -", "tab 5 a"}), observer.log);

  // A popup keeps its own edge under its new key.
  EXPECT_TRUE(registry.Rekey(-2, 6));
  EXPECT_EQ(5, registry.PopupOpener(6));
  EXPECT_TRUE(registry.PopupTargetMatches(6, "popup"));
  registry.observers().RemoveStatusObserver(&observer);
}

TEST(MagicanLaneRegistryTest, RekeyRefusesWithoutChangingAnything) {
  LaneRegistry registry;
  registry.Own("a", -1);
  registry.Own("b", 5);
  EXPECT_FALSE(registry.Rekey(-1, 5));  // `to` is another lane's.
  EXPECT_FALSE(registry.Rekey(-9, 6));  // Nobody owns `from`.
  EXPECT_FALSE(registry.Rekey(-1, -1));
  EXPECT_FALSE(registry.Rekey(-1, 0));
  EXPECT_TRUE(registry.IsOwned("a", -1));
  EXPECT_TRUE(registry.IsOwned("b", 5));
}

}  // namespace
}  // namespace magician::automation
