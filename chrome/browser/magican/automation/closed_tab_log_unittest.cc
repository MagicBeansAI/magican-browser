// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/closed_tab_log.h"

#include "base/strings/string_number_conversions.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::automation {
namespace {

const base::TimeTicks kT0 = base::TimeTicks() + base::Minutes(1);

ClosedTabLog::Clock OpenRun() {
  ClosedTabLog::Clock clock;
  clock.run_is_open = true;
  return clock;
}

ClosedTabLog::Clock EndedRun() {
  ClosedTabLog::Clock clock;
  clock.run_is_open = false;
  return clock;
}

// One clock for every lane. A test that distinguishes lanes passes its own.
auto EveryLane(ClosedTabLog::Clock clock) {
  return [clock](const std::string&) { return clock; };
}

void Track(ClosedTabLog& log,
           const std::string& lane,
           TabKey handle,
           const std::string& target_id) {
  log.NoteTracked(lane, handle, target_id, kT0, EveryLane(OpenRun()));
}

std::vector<std::string> Closed(ClosedTabLog& log,
                                base::TimeTicks now,
                                ClosedTabLog::Clock clock) {
  return log.ClosedTabs("lane", now, EveryLane(clock));
}

// A contents swap records nothing. The handle dying closes every id that
// was live on it, oldest first.
TEST(MagicanClosedTabLogTest, DeathRecordsEveryLiveId) {
  ClosedTabLog log;
  Track(log, "lane", 1, "live");
  log.NoteLiveId(1, "replaced", kT0 + base::Seconds(1));
  // An untracked handle records nothing.
  log.NoteLiveId(9, "other", kT0 + base::Seconds(1));
  EXPECT_TRUE(Closed(log, kT0 + base::Seconds(2), OpenRun()).empty());

  log.NoteHandleClosed(1, kT0 + base::Seconds(3));
  EXPECT_EQ((std::vector<std::string>{"live", "replaced"}),
            Closed(log, kT0 + base::Seconds(4), OpenRun()));
  // A second death does not record the ids again.
  log.NoteHandleClosed(1, kT0 + base::Seconds(5));
  EXPECT_EQ((std::vector<std::string>{"live", "replaced"}),
            Closed(log, kT0 + base::Seconds(6), OpenRun()));
}

TEST(MagicanClosedTabLogTest, UntrackedPinAndThe65thPinAreRefused) {
  ClosedTabLog log;
  ClosedTabLog::PinResult missing =
      log.Pin("lane", "nope", kT0, EveryLane(OpenRun()));
  EXPECT_FALSE(missing.pinned);
  EXPECT_EQ("unbound", missing.reason);

  Track(log, "lane", 1, "kept");
  ClosedTabLog::PinResult untracked =
      log.Pin("lane", "nope", kT0, EveryLane(OpenRun()));
  EXPECT_FALSE(untracked.pinned);
  EXPECT_EQ("untracked", untracked.reason);

  ClosedTabLog::PinResult first =
      log.Pin("lane", "kept", kT0, EveryLane(OpenRun()));
  ASSERT_TRUE(first.pinned);
  for (int i = 2; i <= static_cast<int>(ClosedTabLog::kMaxPins); ++i) {
    const std::string id = base::NumberToString(i);
    Track(log, "lane", i, id);
    ClosedTabLog::PinResult pinned =
        log.Pin("lane", id, kT0, EveryLane(OpenRun()));
    ASSERT_TRUE(pinned.pinned) << id;
  }
  Track(log, "lane", 65, "overflow");
  ClosedTabLog::PinResult full =
      log.Pin("lane", "overflow", kT0, EveryLane(OpenRun()));
  EXPECT_FALSE(full.pinned);
  EXPECT_EQ("full", full.reason);
  // A repeat at the cap is also a refusal, and it adds no registration.
  ClosedTabLog::PinResult repeat =
      log.Pin("lane", "kept", kT0, EveryLane(OpenRun()));
  EXPECT_FALSE(repeat.pinned);
  EXPECT_EQ("full", repeat.reason);
  // The refusal changes nothing: the first pin still matches.
  ClosedTabLog::UnpinResult still =
      log.Unpin("lane", "kept", first.generation, kT0, EveryLane(OpenRun()));
  EXPECT_TRUE(still.unpinned);
}

TEST(MagicanClosedTabLogTest, WrongGenerationUnpinLeavesThePin) {
  ClosedTabLog log;
  Track(log, "lane", 1, "kept");
  ClosedTabLog::PinResult pin =
      log.Pin("lane", "kept", kT0, EveryLane(OpenRun()));
  ASSERT_TRUE(pin.pinned);
  ClosedTabLog::UnpinResult wrong =
      log.Unpin("lane", "kept", pin.generation + 1, kT0, EveryLane(OpenRun()));
  EXPECT_FALSE(wrong.unpinned);
  EXPECT_EQ("generation", wrong.reason);
  ClosedTabLog::PinResult again =
      log.Pin("lane", "kept", kT0, EveryLane(OpenRun()));
  EXPECT_TRUE(again.pinned);
  EXPECT_NE(pin.generation, again.generation);
  // Unpinning the first registration leaves the second.
  ClosedTabLog::UnpinResult first =
      log.Unpin("lane", "kept", pin.generation, kT0, EveryLane(OpenRun()));
  EXPECT_TRUE(first.unpinned);
  ClosedTabLog::UnpinResult spent =
      log.Unpin("lane", "kept", pin.generation, kT0, EveryLane(OpenRun()));
  EXPECT_FALSE(spent.unpinned);
  EXPECT_EQ("generation", spent.reason);
  ClosedTabLog::UnpinResult second =
      log.Unpin("lane", "kept", again.generation, kT0, EveryLane(OpenRun()));
  EXPECT_TRUE(second.unpinned);
}

TEST(MagicanClosedTabLogTest, IdleReclaimWaitsForTheRunToEnd) {
  ClosedTabLog log;
  Track(log, "lane", 1, "live");
  log.NoteHandleClosed(1, kT0);
  const base::TimeTicks later = kT0 + ClosedTabLog::kIdleReclaim;
  EXPECT_EQ(std::vector<std::string>{"live"}, Closed(log, later, OpenRun()));

  ClosedTabLog held;
  Track(held, "lane", 1, "live");
  held.NoteHandleClosed(1, kT0);
  ClosedTabLog::Clock busy = EndedRun();
  busy.live_connections = 1;
  EXPECT_EQ(std::vector<std::string>{"live"}, Closed(held, later, busy));

  ClosedTabLog idle;
  Track(idle, "lane", 1, "live");
  idle.NoteHandleClosed(1, kT0);
  EXPECT_TRUE(Closed(idle, later, EndedRun()).empty());
  ClosedTabLog::PinResult rebound =
      idle.Pin("lane", "live", later, EveryLane(EndedRun()));
  EXPECT_FALSE(rebound.pinned);
  EXPECT_EQ("unbound", rebound.reason);
}

// A new open run keeps ids that already closed. Nothing clears the log, so
// GrantLane cannot drop them.
TEST(MagicanClosedTabLogTest, AnOpenRunKeepsClosedIds) {
  ClosedTabLog log;
  Track(log, "lane", 1, "old");
  log.NoteHandleClosed(1, kT0);
  Track(log, "lane", 2, "new");
  const base::TimeTicks later = kT0 + ClosedTabLog::kIdleReclaim;
  EXPECT_EQ(std::vector<std::string>{"old"}, Closed(log, later, OpenRun()));
}

// Re-binding the current id after the lane let the handle go owns the
// earlier id again. The cap drops a released id instead.
TEST(MagicanClosedTabLogTest, ReownKeepsTheEarlierId) {
  ClosedTabLog log;
  Track(log, "lane", 1, "live");
  log.NoteLiveId(1, "replaced", kT0 + base::Seconds(1));
  log.NoteReleased(1);
  Track(log, "lane", 1, "replaced");
  for (size_t i = 2; i <= ClosedTabLog::kMaxTrackedIds; ++i) {
    const std::string id = base::NumberToString(i);
    const TabKey handle = static_cast<TabKey>(i + 10);
    Track(log, "lane", handle, id);
    log.NoteReleased(handle);
  }
  log.NoteHandleClosed(1, kT0 + base::Seconds(2));
  EXPECT_EQ((std::vector<std::string>{"live", "replaced"}),
            Closed(log, kT0 + base::Seconds(3), OpenRun()));
}

TEST(MagicanClosedTabLogTest, CapKeepsPinsAndOwnedIds) {
  ClosedTabLog log;
  Track(log, "lane", 1, "pinned");
  log.NoteReleased(1);
  ClosedTabLog::PinResult pin =
      log.Pin("lane", "pinned", kT0, EveryLane(OpenRun()));
  ASSERT_TRUE(pin.pinned);
  Track(log, "lane", 2, "owned");
  for (size_t i = 3; i <= ClosedTabLog::kMaxTrackedIds; ++i) {
    const std::string id = base::NumberToString(i);
    Track(log, "lane", static_cast<TabKey>(i), id);
    log.NoteReleased(static_cast<TabKey>(i));
  }
  // One past the cap evicts the oldest unpinned id the lane no longer owns.
  Track(log, "lane", 2000, "fresh");
  log.NoteHandleClosed(3, kT0);
  EXPECT_TRUE(Closed(log, kT0, OpenRun()).empty());
  log.NoteHandleClosed(4, kT0);
  EXPECT_EQ(std::vector<std::string>{"4"}, Closed(log, kT0, OpenRun()));
  ClosedTabLog::PinResult still =
      log.Pin("lane", "pinned", kT0, EveryLane(OpenRun()));
  EXPECT_TRUE(still.pinned);
  EXPECT_NE(pin.generation, still.generation);
  log.NoteHandleClosed(2, kT0);
  EXPECT_EQ((std::vector<std::string>{"4", "owned"}),
            Closed(log, kT0, OpenRun()));
}

// An operation on lane A reclaims lane B once B is idle, and leaves B when
// B's run is still open. The pin goes with the reclaimed lane.
TEST(MagicanClosedTabLogTest, TouchingOneLaneReclaimsOnlyAnIdleLane) {
  const base::TimeTicks later = kT0 + ClosedTabLog::kIdleReclaim;
  ClosedTabLog idle;
  Track(idle, "b", 1, "old");
  idle.NoteHandleClosed(1, kT0);
  ASSERT_TRUE(idle.Pin("b", "old", kT0, EveryLane(OpenRun())).pinned);
  auto ended_b = [](const std::string& lane) {
    ClosedTabLog::Clock clock;
    clock.run_is_open = lane == "a";
    return clock;
  };
  idle.NoteTracked("a", 2, "fresh", later, ended_b);
  // An open-run clock would not reclaim B. B is already gone.
  ClosedTabLog::PinResult gone =
      idle.Pin("b", "old", later, EveryLane(OpenRun()));
  EXPECT_FALSE(gone.pinned);
  EXPECT_EQ("unbound", gone.reason);
  idle.NoteHandleClosed(2, later);
  EXPECT_EQ(std::vector<std::string>{"fresh"},
            idle.ClosedTabs("a", later, EveryLane(OpenRun())));

  ClosedTabLog open;
  Track(open, "b", 1, "old");
  open.NoteHandleClosed(1, kT0);
  auto open_b = [](const std::string& lane) {
    ClosedTabLog::Clock clock;
    clock.run_is_open = lane == "b";
    return clock;
  };
  open.NoteTracked("a", 2, "fresh", later, open_b);
  EXPECT_EQ(std::vector<std::string>{"old"},
            open.ClosedTabs("b", later, EveryLane(OpenRun())));
}

// Releasing the handle, then binding it to another lane, records the close
// in both. The replacement id belongs only to the lane that still owns it.
TEST(MagicanClosedTabLogTest, ReboundHandleClosesInEveryLane) {
  ClosedTabLog log;
  Track(log, "a", 1, "X");
  log.NoteReleased(1);
  Track(log, "b", 1, "X");
  log.NoteLiveId(1, "Y", kT0 + base::Seconds(1));
  log.NoteHandleClosed(1, kT0 + base::Seconds(2));
  EXPECT_EQ(std::vector<std::string>{"X"},
            log.ClosedTabs("a", kT0 + base::Seconds(3), EveryLane(OpenRun())));
  EXPECT_EQ((std::vector<std::string>{"X", "Y"}),
            log.ClosedTabs("b", kT0 + base::Seconds(3), EveryLane(OpenRun())));
}

}  // namespace
}  // namespace magican::automation
