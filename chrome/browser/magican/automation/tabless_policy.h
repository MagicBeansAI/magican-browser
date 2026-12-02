// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_TABLESS_POLICY_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_TABLESS_POLICY_H_

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/feature_list.h"
#include "base/time/time.h"
#include "chrome/browser/magican/automation/tab_key.h"
#include "ui/gfx/geometry/size.h"

// Browser-independent rules for tab-less lanes (P5-headless (a),
// plans/work/out/design-C1impl-p5-tabless.md): the key space, the size
// clamp, the partition slot pool and the limits. TablessLaneStore
// (tabless_lanes.h) applies them to real WebContents.
namespace magican::automation::tabless {

// Tab-less lanes, default off. Needs chrome::features::
// kMagicanNativeAutomation too (on by default): the host that reads it exists
// only then.
BASE_DECLARE_FEATURE(kMagicanTablessLanes);

// Contract v1.3: the control hello's `tabless.version`.
inline constexpr int kVersion = 1;
// grantLane's `surface` value.
inline constexpr std::string_view kSurfaceName = "tabless";
// StoragePartitionConfig's partition domain: [a-z]+ only.
inline constexpr std::string_view kPartitionDomain = "magicanlane";

// Concurrent tab-less lanes: one in-memory partition slot each.
inline constexpr size_t kMaxLanes = 4;
// Live tab-less targets per lane, popups included.
inline constexpr size_t kMaxTargetsPerLane = 8;
// Revoke or loss of every Magician control connection: reclaim after this,
// unless a grant or a control connection comes back first (D6).
inline constexpr base::TimeDelta kOrphanGrace = base::Seconds(60);
// No scoped connection for this long: reclaim.
inline constexpr base::TimeDelta kIdleReclaim = base::Minutes(5);
// After critical memory pressure has reclaimed the idle lanes, wait this
// long before reclaiming the busiest lane too.
inline constexpr base::TimeDelta kCriticalEscalation = base::Seconds(10);
// A dialog no client answered is dismissed after this.
inline constexpr base::TimeDelta kDialogTimeout = base::Seconds(30);

inline constexpr int kDefaultWidth = 1280;
inline constexpr int kDefaultHeight = 800;
inline constexpr int kMinWidth = 320;
inline constexpr int kMaxWidth = 3840;
inline constexpr int kMinHeight = 240;
inline constexpr int kMaxHeight = 2160;

// Tab handles are positive (components/tabs/public/supports_handles.h), so
// tab-less targets take negative keys and the two spaces never meet.
inline bool IsTablessKey(TabKey key) {
  return key < 0;
}

// Target.createTarget's width and height, clamped. A missing or
// non-positive value takes the default.
gfx::Size ClampSize(std::optional<int> width, std::optional<int> height);

// "slot<N>".
std::string PartitionName(int slot);

enum class ReclaimReason {
  kIdle,
  kOrphaned,
  kMemory,
  kLimit,
};
// Magican.tablessReclaimed's `reason`.
std::string_view ReclaimReasonName(ReclaimReason reason);

enum class Pressure {
  kNone,
  kModerate,
  kCritical,
};
// Moderate and critical pressure refuse new lanes and targets.
inline bool AcceptsNewWork(Pressure pressure) {
  return pressure == Pressure::kNone;
}

// Which lane to reclaim under critical pressure once the idle lanes are
// gone: the one with the most live targets; the smallest name breaks a tie,
// so the choice does not depend on map order. Empty when `targets` is.
std::optional<std::string> BusiestLane(
    const std::map<std::string, size_t>& targets);

// The partition slots. A lane holds one slot from its grant until its run
// ends; the slot then drains (its contents may still be closing, or a
// promoted tab may still use it), is wiped, and only then is free again. A
// slot whose wipe failed is retired until restart: it is never handed to
// another run. UI thread.
class SlotPool {
 public:
  explicit SlotPool(size_t size = kMaxLanes);
  SlotPool(const SlotPool&) = delete;
  SlotPool& operator=(const SlotPool&) = delete;
  ~SlotPool();

  // The lane's slot, reserving the lowest free one when it has none.
  // nullopt when every slot is held, draining or retired.
  std::optional<int> Reserve(const std::string& lane);
  std::optional<int> SlotOf(const std::string& lane) const;
  // The lane lets its slot go: the slot drains. Returns it, or nullopt
  // when the lane held none.
  std::optional<int> Release(const std::string& lane);
  // The draining slot's wipe finished. `ok` frees it; otherwise it is
  // retired. A slot that is not draining is left alone.
  void FinishWipe(int slot, bool ok);
  // The profile behind the partitions went away: every slot is free again
  // (retired ones too: their partitions died with it).
  void Reset();

  bool IsDraining(int slot) const;
  size_t FreeCount() const;
  size_t size() const { return states_.size(); }

 private:
  enum class State {
    kFree,
    kHeld,
    kDraining,
    kRetired,
  };

  std::vector<State> states_;
  std::map<std::string, int> lanes_;
};

}  // namespace magican::automation::tabless

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_TABLESS_POLICY_H_
