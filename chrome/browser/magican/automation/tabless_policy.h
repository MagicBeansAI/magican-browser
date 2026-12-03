// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_TABLESS_POLICY_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_TABLESS_POLICY_H_

#include <cstddef>
#include <cstdint>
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

// Tab-less lanes and isolated visible lanes. On by default on macOS (T5's
// engine cutover depends on it), off elsewhere. Needs chrome::features::
// kMagicanNativeAutomation too (on by default): the host that reads it exists
// only then.
BASE_DECLARE_FEATURE(kMagicanTablessLanes);

// Contract v1.3: the control hello's `tabless.version`.
inline constexpr int kVersion = 1;
// grantLane's `surface` value.
inline constexpr std::string_view kSurfaceName = "tabless";
// StoragePartitionConfig's partition domain: [a-z]+ only.
inline constexpr std::string_view kPartitionDomain = "magicanlane";

// Contract v1.3.1 (T5 H2): an isolated visible lane. grantLane's
// `partition` value, and the surface it needs.
inline constexpr std::string_view kIsolatedPartitionValue = "isolated";
inline constexpr std::string_view kIsolatedSurface = "own_window";
// The partition name prefix of a slot an isolated visible lane holds
// ("isolated<N>"; a tab-less lane's slot is "slot<N>"). Spelled out in
// chrome_download_manager_delegate.cc, which refuses downloads from it
// without depending on this target.
inline constexpr std::string_view kIsolatedPartitionPrefix = "isolated";
// The fixed refusal on a headless browser; automation_service.h's
// kHeadlessNoWindowRefusal (static_assert in browser_automation_host.cc).
inline constexpr std::string_view kNoWindowRefusal =
    "no window on a headless browser";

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

// "slot<N>" for a tab-less lane's slot, "isolated<N>" for an isolated
// visible lane's (v1.3.1). The two kinds never share a partition, so a slot
// that changes kind between runs starts in a jar of its own kind.
std::string PartitionName(int slot, bool isolated);

// Magican.grantLane with `partition` (contract v1.3.1). What the session
// knows about the request and the connection.
struct IsolatedGrantRequest {
  // grantLane's `surface`, empty when absent.
  std::string_view surface;
  // grantLane's `partition`.
  std::string_view partition;
  bool headless = false;
  // A verified Magician control connection (not Edge's) on a browser that
  // serves isolated visible lanes.
  bool available = false;
};
// The fixed -32602 text that refuses the request, or nullopt to grant it.
// In order: an unknown partition, a surface other than own_window, a
// headless browser, an unavailable connection or browser.
std::optional<std::string_view> IsolatedGrantRefusal(
    const IsolatedGrantRequest& request);

// C1, 4 Dec 05:50 (v1.3.1): when an isolated lane ends (closeLane,
// revokeLane, owner loss), a tab on its partition that the user keeps gets
// a one-line notice and closes after a fixed delay; the lane's own tabs
// close at once. The delay holds the slot: it drains until those tabs go.
inline constexpr base::TimeDelta kCloseNoticeDelay = base::Seconds(3);
inline constexpr std::string_view kCloseNoticeText =
    "This Magican window is closing; its pages were temporary";

// Whether a tab on the ending lane's partition is the user's to see out:
// they took it (`user_held`), closeLane's keepTabs left it
// (`ended_run_keep_tabs`), or the lane no longer owns it (closeLane handed
// it back, or it is a window the lane never claimed).
bool KeptThroughClose(bool user_held,
                      bool owned_by_lane,
                      std::optional<bool> ended_run_keep_tabs);

// X1 T5 r1 I-3: what a due notice does. The close is bound to the contents
// that was noticed and the partition being retired: a tab the user closed
// is gone; a tab whose contents was swapped (a discard) keeps its
// replacement; a contents that no longer lives in the retiring partition is
// not the lane's to close.
// X1 T5 r2 I-3: and only while the drain it was queued for is the slot's
// current one (SlotPool::IsCurrentDrain); a later run at the same slot is
// never touched by an earlier run's notice.
enum class NoticeDelivery {
  kClose,
  kStaleDrain,
  kGone,
  kSwapped,
  kForeignPartition,
};
NoticeDelivery DecideNoticeDelivery(bool current_drain,
                                    bool tab_present,
                                    bool same_contents,
                                    bool same_partition);

// The kept tabs waiting out their notice. A tab is noticed once: a second
// Add is refused, so it never gets a second notice or a second close.
// UI thread.
class CloseNotices {
 public:
  CloseNotices();
  CloseNotices(const CloseNotices&) = delete;
  CloseNotices& operator=(const CloseNotices&) = delete;
  ~CloseNotices();

  // Records `tab` as noticed at `now`, due at now + kCloseNoticeDelay.
  // False when it is already waiting.
  bool Add(TabKey tab, base::TimeTicks now);
  // The tabs due by `now`, removed, ascending by key. A tab the user closed
  // meanwhile is returned too; the caller finds it gone.
  std::vector<TabKey> TakeDue(base::TimeTicks now);
  // The earliest deadline, or nullopt when none is waiting.
  std::optional<base::TimeTicks> NextDeadline() const;
  bool empty() const { return deadlines_.empty(); }

 private:
  std::map<TabKey, base::TimeTicks> deadlines_;
};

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
  // nullopt when every slot is held, draining or retired. `isolated`
  // (v1.3.1) records the kind of a newly reserved slot; a lane that already
  // holds one keeps it, whatever kind is asked.
  std::optional<int> Reserve(const std::string& lane, bool isolated = false);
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
  // X1 T5 r2 I-3: the slot's reservation identity. It moves on whenever the
  // slot is reserved or starts draining (and on Reset), so work posted for
  // one drain can tell it from any later reservation or drain of the slot.
  uint64_t Generation(int slot) const;
  // The slot is draining and `generation` is that drain's.
  bool IsCurrentDrain(int slot, uint64_t generation) const;
  // The kind of the slot's latest reservation: it names the partition the
  // slot's users live in, so it holds while the slot drains and is wiped,
  // and changes only when a free slot is reserved again (or on Reset).
  bool IsIsolated(int slot) const;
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
  std::vector<bool> isolated_;
  std::vector<uint64_t> generations_;
  std::map<std::string, int> lanes_;
};

}  // namespace magican::automation::tabless

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_TABLESS_POLICY_H_
