// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_CLOSED_TAB_LOG_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_CLOSED_TAB_LOG_H_

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "base/time/time.h"
#include "chrome/browser/magican/automation/lane_observers.h"

namespace magican::automation {

// In-memory proof that a tracked DevTools target id's tab handle died.
// One log per browser. It dies with the process, the same way lane tokens
// do. GrantLane does not clear it.
//
// The key is the DevTools target id. A contents swap updates the handle's
// live id and records nothing closed. The handle dying closes every id that
// was live on it while the lane tracked it. A pin stays on the id it was
// given.
class ClosedTabLog {
 public:
  // Tracked ids per lane, pins and currently owned ids included. Closed ids
  // share this cap. There is no overflow list.
  static constexpr size_t kMaxTrackedIds = 1024;
  static constexpr size_t kMaxPins = 64;
  // Drop a lane's log only after the run has ended, no scoped connection is
  // left, and nothing has touched the log for this long.
  static constexpr base::TimeDelta kIdleReclaim = base::Hours(6);

  // What the caller knows about the run. The log does not read the registry.
  struct Clock {
    bool run_is_open = false;
    int live_connections = 0;
  };

  // The lane gained `target_id` on `handle` (Own, Bind, or ClaimPopup).
  void NoteTracked(const std::string& lane,
                   TabKey handle,
                   const std::string& target_id,
                   base::TimeTicks now,
                   Clock clock);

  // Contents replacement: `target_id` is now the live id of a tracked
  // handle. The previous id stays tracked and is not closed. An untracked
  // handle records nothing.
  void NoteLiveId(TabKey handle,
                  const std::string& target_id,
                  base::TimeTicks now);

  // The handle died. Every id that was live on it is closed, oldest first.
  void NoteHandleClosed(TabKey handle, base::TimeTicks now);

  // The lane let the handle go without the tab dying (keepTabs, a bound
  // tab). The ids stay tracked, are not closed, and may be evicted.
  void NoteReleased(TabKey handle);

  struct PinResult {
    bool pinned = false;
    // "unbound", "untracked", or "full" when `pinned` is false.
    std::string reason;
    int generation = 0;
  };
  PinResult Pin(const std::string& lane,
                const std::string& target_id,
                base::TimeTicks now,
                Clock clock);

  struct UnpinResult {
    bool unpinned = false;
    // "generation" when `unpinned` is false.
    std::string reason;
  };
  UnpinResult Unpin(const std::string& lane,
                    const std::string& target_id,
                    int generation,
                    base::TimeTicks now,
                    Clock clock);

  // Closed ids, oldest first. An unknown or reclaimed lane is empty, and
  // empty is not proof. A query of a live log touches it.
  std::vector<std::string> ClosedTabs(const std::string& lane,
                                      base::TimeTicks now,
                                      Clock clock);

 private:
  struct Id {
    std::string target_id;
    TabKey handle = 0;
    bool closed = false;
    bool pinned = false;
    // False once the lane has released the handle or the handle has died.
    // Historical ids of a handle the lane still owns stay true, so a
    // pre-replacement id is not evicted before the handle dies.
    bool handle_owned = true;
    int generation = 0;
  };
  struct Lane {
    base::TimeTicks touched;
    std::vector<Id> ids;
    // Closed target ids, oldest close first.
    std::vector<std::string> closed;
  };

  // Drops the lane when the idle rule says so. True when the lane is gone.
  bool ReclaimIfIdle(const std::string& lane,
                     base::TimeTicks now,
                     Clock clock);
  void DropLane(const std::string& lane);
  Lane* Find(const std::string& lane);
  // Makes one slot. False when every id is pinned or still owned.
  bool EvictOne(const std::string& lane, Lane& state);
  void ForgetHandleIfGone(const std::string& lane, TabKey handle);
  // `NoteTracked` means the lane has `handle` again. Earlier ids of that
  // handle stay, so the cap does not drop them before the handle dies.
  void MarkHandleOwned(Lane& state, TabKey handle);
  void Touch(Lane& state, base::TimeTicks now);

  std::map<std::string, Lane> lanes_;
  // Handle to the lane that tracked it. Death and a contents swap do not
  // ask the registry, which may already have dropped the tab.
  std::map<TabKey, std::string> handle_lane_;
  int next_generation_ = 1;
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_CLOSED_TAB_LOG_H_
