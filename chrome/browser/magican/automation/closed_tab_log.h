// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_CLOSED_TAB_LOG_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_CLOSED_TAB_LOG_H_

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "base/functional/function_ref.h"
#include "base/time/time.h"
#include "chrome/browser/magican/automation/lane_observers.h"

namespace magican::automation {

// In-memory proof that a tracked DevTools target id's tab handle died.
// One log per browser. It dies with the process, the same way lane tokens
// do. GrantLane does not clear it.
//
// The key is the DevTools target id. A contents swap updates the handle's
// live id and records nothing closed. The handle dying closes every id that
// was live on it, in every lane that tracked it. A pin is one registration
// on the id it was given. A later pin of the same id is another
// registration.
class ClosedTabLog {
 public:
  ClosedTabLog();
  ~ClosedTabLog();

  // Tracked ids per lane, pins and currently owned ids included. Closed ids
  // share this cap. There is no overflow list.
  static constexpr size_t kMaxTrackedIds = 1024;
  // Pin registrations per lane, not pinned ids. Two pins of one id use two.
  static constexpr size_t kMaxPins = 64;
  // Drop a lane's log only after the run has ended, no scoped connection is
  // left, and nothing has touched the log for this long. A call that names
  // one lane applies this to every lane.
  static constexpr base::TimeDelta kIdleReclaim = base::Hours(6);

  // What the caller knows about one run. The log does not read the registry.
  struct Clock {
    bool run_is_open = false;
    int live_connections = 0;
  };
  // One clock per lane. A sweep asks for every lane the log still holds.
  using ClockFor = base::FunctionRef<Clock(const std::string& lane)>;

  // The lane gained `target_id` on `handle` (Own, Bind, or ClaimPopup).
  void NoteTracked(const std::string& lane,
                   TabKey handle,
                   const std::string& target_id,
                   base::TimeTicks now,
                   ClockFor clock_for);

  // Contents replacement: `target_id` is now the live id of a tracked
  // handle. The previous id stays tracked and is not closed. The new id is
  // added only where the handle is still owned. An untracked handle records
  // nothing.
  void NoteLiveId(TabKey handle,
                  const std::string& target_id,
                  base::TimeTicks now);

  // The handle died. Every id that was live on it is closed, in every lane
  // that tracked the handle, oldest first within that lane.
  void NoteHandleClosed(TabKey handle, base::TimeTicks now);

  // The lane let the handle go without the tab dying (keepTabs, a bound
  // tab). The ids stay tracked, are not closed, and may be evicted. Each
  // lane that tracked the handle loses the owned bit. The registry has one
  // owner, so a later bind is a new lane that still owns it.
  void NoteReleased(TabKey handle);

  struct PinResult {
    bool pinned = false;
    // "unbound", "untracked", or "full" when `pinned` is false.
    std::string reason;
    int generation = 0;
  };
  // Adds one registration and returns a new generation, including when the
  // id is already pinned. Unpin of that generation releases only that
  // registration.
  PinResult Pin(const std::string& lane,
                const std::string& target_id,
                base::TimeTicks now,
                ClockFor clock_for);

  struct UnpinResult {
    bool unpinned = false;
    // "generation" when `unpinned` is false.
    std::string reason;
  };
  UnpinResult Unpin(const std::string& lane,
                    const std::string& target_id,
                    int generation,
                    base::TimeTicks now,
                    ClockFor clock_for);

  // Closed ids, oldest first. An unknown or reclaimed lane is empty, and
  // empty is not proof. A query of a live log touches it.
  std::vector<std::string> ClosedTabs(const std::string& lane,
                                      base::TimeTicks now,
                                      ClockFor clock_for);

 private:
  struct Id {
    std::string target_id;
    TabKey handle = 0;
    bool closed = false;
    // False once this lane has released the handle or the handle has died.
    // Historical ids of a handle the lane still owns stay true, so a
    // pre-replacement id is not evicted before the handle dies.
    bool handle_owned = true;
    // One entry per pinClosedTab. Empty means the id is not pinned.
    std::vector<int> generations;
  };
  struct Lane {
    base::TimeTicks touched;
    std::vector<Id> ids;
    // Closed target ids, oldest close first.
    std::vector<std::string> closed;
  };

  // Drops every lane the idle rule says to drop. The named call then
  // proceeds on whatever of its lane is left.
  void ReclaimIdle(base::TimeTicks now, ClockFor clock_for);
  // Drops `lane` when the idle rule says so. True when the lane is gone.
  bool ReclaimIfIdle(const std::string& lane,
                     base::TimeTicks now,
                     Clock clock);
  void DropLane(const std::string& lane);
  Lane* Find(const std::string& lane);
  // Makes one slot. False when every id is pinned or still owned.
  bool EvictOne(const std::string& lane, Lane& state);
  void ForgetHandleIfGone(const std::string& lane, TabKey handle);
  void ReleaseHandleLane(TabKey handle, const std::string& lane);
  // `NoteTracked` means the lane has `handle` again. Earlier ids of that
  // handle stay, so the cap does not drop them before the handle dies.
  void MarkHandleOwned(Lane& state, TabKey handle);
  void Touch(Lane& state, base::TimeTicks now);

  std::map<std::string, Lane> lanes_;
  // Handle to every lane that tracked it. A death closes the id in each.
  // A contents swap asks the set and adds the new id only where the handle
  // is still owned. Neither path asks the registry, which may already have
  // dropped the tab.
  std::map<TabKey, std::set<std::string>> handle_lane_;
  int next_generation_ = 1;
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_CLOSED_TAB_LOG_H_
