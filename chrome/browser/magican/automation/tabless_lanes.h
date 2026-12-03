// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_TABLESS_LANES_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_TABLESS_LANES_H_

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/memory_coordinator/memory_consumer.h"
#include "base/timer/timer.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/automation/automation_session.h"
#include "chrome/browser/magican/automation/tab_key.h"
#include "chrome/browser/magican/automation/tabless_policy.h"
#include "content/public/browser/javascript_dialog_manager.h"
#include "content/public/browser/web_contents_delegate.h"
#include "ui/gfx/geometry/size.h"

class GURL;
class Profile;

namespace content {
class RenderFrameHost;
class StoragePartitionConfig;
class WebContents;
}  // namespace content

namespace magican::automation {

class BrowserAutomationHost;

// Offscreen lane targets (contract v1.3, P5-headless (a),
// plans/work/out/design-C1impl-p5-tabless.md). Owns each tab-less
// WebContents under a negative TabKey, its delegate, the lane's in-memory
// partition slot and the lane's timers. LaneRegistry stays the authority
// for ownership: the store only knows which lane and slot a contents was
// made for. Owned by BrowserAutomationHost. UI thread.
class TablessLaneStore : public content::WebContentsDelegate,
                         public base::PassiveMemoryConsumer {
 public:
  explicit TablessLaneStore(BrowserAutomationHost* host);
  TablessLaneStore(const TablessLaneStore&) = delete;
  TablessLaneStore& operator=(const TablessLaneStore&) = delete;
  ~TablessLaneStore() override;

  // Lanes.
  // Reserves the lane's slot (idempotent), clears a reclaim, cancels its
  // orphan timer and arms its idle timer when no scoped connection is up.
  AutomationHost::TablessGrant GrantLane(const std::string& lane);
  // Contract v1.3.1 (T5 H2): the same for an isolated visible lane, whose
  // slot partition backs visible tabs in a window of the lane's own. No
  // idle timer: the user may be looking at the window. kUnavailable when
  // the lane holds a run of the other kind.
  AutomationHost::TablessGrant GrantIsolatedLane(const std::string& lane);
  // From the first tab-less grant until the run ends. A reclaimed lane
  // stays tab-less (its createTarget is refused) until it ends or is
  // granted again.
  bool IsTablessLane(const std::string& lane) const;
  // The same for an isolated visible lane. A reclaimed one stays isolated,
  // so its createTarget is refused instead of opening in the user's jar.
  bool IsIsolatedLane(const std::string& lane) const;
  // revokeLane: a tab-less lane starts its orphan timer (D6); an isolated
  // lane's window closes and its slot drains now (v1.3.1).
  void OnLaneRevoked(const std::string& lane);
  // Revoke, or no Magician control connection: reclaim after
  // tabless::kOrphanGrace unless GrantLane or a control connection comes
  // first.
  void StartOrphanTimer(const std::string& lane);
  void OnControlConnectionChanged(bool connected);
  void OnLaneConnectionsChanged(const std::string& lane, int live);
  // A grant for a visible run of a lane whose tab-less run was revoked: the
  // lane's slot drains, then is wiped; that run's targets close.
  void EndLane(const std::string& lane);
  // Magician's closeLane ended the run (a registry observer call). The
  // slot reservation goes at once, so a fresh grant gets a fresh jar; the
  // run's targets close on a posted task (X1 I-2).
  void OnRunEnded(const std::string& lane);
  // The automation profile is going away: every target is destroyed now.
  void OnProfileWillBeDestroyed();

  // Isolated visible lanes (v1.3.1). A new, not yet loaded contents in the
  // lane's slot partition, excluded from session persistence, for the host
  // to put in the lane's window. It counts as a user of the slot until it is
  // destroyed. Null when the lane is not a live isolated lane.
  std::unique_ptr<content::WebContents> CreateIsolatedContents(
      const std::string& lane,
      const GURL& url);
  // X1 T5 r2 I-3: `generation` is the slot's current drain
  // (tabless::SlotPool::IsCurrentDrain). Work queued for an earlier drain
  // or reservation of the slot must do nothing.
  bool IsCurrentDrain(int slot, uint64_t generation) const;
  // Targets.
  base::expected<TabKey, AutomationHost::TablessCreateError> Create(
      const std::string& lane,
      const GURL& url,
      gfx::Size size);
  // Null for an unknown key or a target that is closing.
  content::WebContents* Contents(TabKey key) const;
  std::optional<TabKey> KeyOf(const content::WebContents* contents) const;
  // The frame's document lives in the slot the key's lane holds.
  bool InLaneSlot(TabKey key, content::RenderFrameHost* frame) const;
  // Live (not closing) targets, ascending by key.
  std::vector<TabKey> LiveKeys() const;
  // Destroys the target soon. False when it is unknown or already closing.
  bool Close(TabKey key);
  // Close was requested and the contents is not destroyed yet.
  bool IsClosing(TabKey key) const;
  // While a client is attached the page renders and reports itself visible
  // (D1, the same as tab capture); detached it is hidden.
  void SetAttached(TabKey key, bool attached);
  // Promotion: hands the contents to a tab strip. Its slot stays pinned
  // until that tab closes. Null when the key is not a live target.
  std::unique_ptr<content::WebContents> TakeForPromotion(TabKey key);
  // Magican.listTablessTargets' `lanes`.
  base::ListValue List() const;

  // content::WebContentsDelegate:
  content::WebContents* OpenURLFromTab(
      content::WebContents* source,
      const content::OpenURLParams& params,
      base::OnceCallback<void(content::NavigationHandle&)>
          navigation_handle_callback) override;
  content::WebContents* AddNewContents(
      content::WebContents* source,
      std::unique_ptr<content::WebContents> new_contents,
      const GURL& target_url,
      WindowOpenDisposition disposition,
      const blink::mojom::WindowFeatures& window_features,
      bool user_gesture,
      bool* was_blocked) override;
  void CloseContents(content::WebContents* source) override;
  void CanDownload(const GURL& url,
                   const std::string& request_method,
                   base::OnceCallback<void(bool)> callback) override;
  bool CanEnterFullscreenModeForTab(
      content::RenderFrameHost* requesting_frame) override;
  content::JavaScriptDialogManager* GetJavaScriptDialogManager(
      content::WebContents* source) override;

 private:
  friend class TablessLanesBrowserTest;

  // Dialogs wait for Page.handleJavaScriptDialog; after
  // tabless::kDialogTimeout they are dismissed (OK for alert, cancel for
  // confirm and prompt). beforeunload always proceeds: there is no user to
  // ask.
  class DialogManager : public content::JavaScriptDialogManager {
   public:
    DialogManager();
    DialogManager(const DialogManager&) = delete;
    DialogManager& operator=(const DialogManager&) = delete;
    ~DialogManager() override;

    void RunJavaScriptDialog(content::WebContents* web_contents,
                             content::RenderFrameHost* render_frame_host,
                             content::JavaScriptDialogType dialog_type,
                             const std::u16string& message_text,
                             const std::u16string& default_prompt_text,
                             DialogClosedCallback callback,
                             bool* did_suppress_message) override;
    void RunBeforeUnloadDialog(content::WebContents* web_contents,
                               content::RenderFrameHost* render_frame_host,
                               bool is_reload,
                               DialogClosedCallback callback) override;
    bool HandleJavaScriptDialog(content::WebContents* web_contents,
                                bool accept,
                                const std::u16string* prompt_override) override;
    void CancelDialogs(content::WebContents* web_contents,
                       bool reset_state) override;

   private:
    struct Pending {
      Pending();
      Pending(Pending&&);
      Pending& operator=(Pending&&);
      ~Pending();

      DialogClosedCallback callback;
      bool is_alert = false;
      std::unique_ptr<base::OneShotTimer> timer;
    };
    void Close(content::WebContents* web_contents,
               bool accept,
               const std::u16string& input);
    void Expire(content::WebContents* web_contents);

    std::map<content::WebContents*, Pending> pending_;
    base::WeakPtrFactory<DialogManager> weak_factory_{this};
  };

  struct Entry {
    Entry();
    Entry(Entry&&);
    Entry& operator=(Entry&&);
    ~Entry();

    std::string lane;
    int slot = 0;
    std::unique_ptr<content::WebContents> contents;
    gfx::Size size;
    // Held while a client is attached (D1).
    base::ScopedClosureRunner capture;
    bool closing = false;
  };

  struct LaneState {
    LaneState();
    ~LaneState();

    // An isolated visible lane (v1.3.1), fixed for the lane's run.
    bool isolated = false;
    // The slot went back to the pool: createTarget is refused until the
    // lane is granted again or its run ends.
    bool reclaimed = false;
    base::OneShotTimer orphan;
    base::OneShotTimer idle;
  };

  // A tab that uses a slot: a promoted target, or a tab of an isolated
  // visible lane (v1.3.1).
  class SlotTabWatcher;

  // base::PassiveMemoryConsumer:
  void OnUpdateMemoryLimit() override;

  tabless::Pressure CurrentPressure() const;
  Profile* GetProfile() const;
  content::StoragePartitionConfig ConfigFor(Profile* profile, int slot) const;
  AutomationHost::TablessGrant Grant(const std::string& lane, bool isolated);
  LaneState* FindLane(const std::string& lane);
  const LaneState* FindLane(const std::string& lane) const;
  size_t LiveCount(const std::string& lane) const;
  // Takes a new contents into the store as a target of `lane` in `slot`.
  TabKey Adopt(const std::string& lane,
               int slot,
               std::unique_ptr<content::WebContents> contents,
               gfx::Size size);
  void Destroy(TabKey key);
  // Closes the lane's live targets, hands its slot back to drain, sends
  // Magican.tablessReclaimed and leaves the lane reclaimed.
  void Reclaim(const std::string& lane, tabless::ReclaimReason reason);
  void ReclaimForMemory();
  void EscalateMemoryReclaim();
  // A slot's user (a target or a promoted tab) went away.
  void ReleaseSlotUse(int slot);
  void MaybeWipe(int slot);
  // A renderer process or a WebContents still uses the slot's partition.
  bool SlotStillInUse(int slot) const;
  void RetryDrains();
  // Closes the live targets of an ended run of `lane` in `slot`.
  void CloseRunTargets(const std::string& lane, std::optional<int> slot);
  // An isolated lane released `slot`: its tabs close for this drain.
  void CloseIsolatedSlot(int slot, const std::string& lane);
  // Isolated visible lanes: closes every tab in the slot's partition, in
  // any window, on a posted task. The lane's window closes with its last
  // tab; the slot drains until they are gone.
  // `lane` is the lane that held it: a tab the user keeps from it closes
  // after a notice (C1, 4 Dec 05:50).
  // `generation` is the drain the release started (X1 T5 r2 I-3): the
  // posted work and every notice it queues are keyed to it.
  void CloseSlotTabs(int slot, const std::string& lane, uint64_t generation);
  void DoCloseSlotTabs(int slot, const std::string& lane, uint64_t generation);
  void WipeSlot(int slot);
  void OnSlotDataCleared(int slot);
  void OnSlotTabGone(SlotTabWatcher* watcher);

  const raw_ptr<BrowserAutomationHost> host_;
  tabless::SlotPool pool_;
  // Targets and promoted tabs still using each slot.
  std::array<int, tabless::kMaxLanes> slot_users_{};
  // A wipe is in flight: the slot is not wiped twice.
  std::array<bool, tabless::kMaxLanes> wiping_{};
  // The slot had a target promoted: retired at release (review C2).
  std::array<bool, tabless::kMaxLanes> promoted_slot_{};
  bool shutting_down_ = false;
  bool profile_gone_ = false;
  std::map<TabKey, Entry> entries_;
  std::map<std::string, std::unique_ptr<LaneState>> lanes_;
  std::vector<std::unique_ptr<SlotTabWatcher>> slot_tabs_;
  TabKey next_key_ = -1;
  DialogManager dialogs_;
  base::OneShotTimer memory_escalation_;
  base::RepeatingTimer drain_retry_;
  std::optional<base::MemoryConsumerRegistration> memory_registration_;
  // Wipe completions only: invalidated when the profile goes, so a wipe of
  // the old profile's partition never touches a new one.
  base::WeakPtrFactory<TablessLaneStore> wipe_weak_factory_{this};
  base::WeakPtrFactory<TablessLaneStore> weak_factory_{this};
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_TABLESS_LANES_H_
