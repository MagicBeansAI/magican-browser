// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_BROWSER_AUTOMATION_HOST_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_BROWSER_AUTOMATION_HOST_H_

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/magican/automation/automation_session.h"
#include "chrome/browser/magican/automation/lane_registry.h"
#include "chrome/browser/magican/automation/rendering_probe.h"
#include "chrome/browser/magican/automation/tabless_policy.h"
#include "chrome/browser/magican/menus/menus_bridge.h"
#include "chrome/common/magican/native_control.mojom.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/ui/browser_tab_strip_tracker.h"
#include "chrome/browser/ui/browser_tab_strip_tracker_delegate.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "components/sessions/core/session_id.h"
#include "components/tab_groups/tab_group_id.h"
#include "content/public/browser/storage_partition_config.h"
#include "content/public/browser/weak_document_ptr.h"

namespace base {
class TickClock;
}  // namespace base

class BrowserWindowInterface;
class GURL;

namespace blink {
class WebInputEvent;
}

namespace content {
class RenderFrameHost;
class StoragePartition;
class WebContents;
class RenderWidgetHost;
}  // namespace content

namespace tabs {
class TabInterface;
}  // namespace tabs

namespace magican::tabs_ui {
class TabManagement;
}  // namespace magican::tabs_ui

namespace magican::wheel {
class WheelController;
struct LessonTapeScope;
}  // namespace magican::wheel

namespace magican::automation {

class TablessLaneStore;

// AutomationHost backed by the real browser: tabs come from the DevTools
// agent hosts of regular-profile tabs, new tabs open through Navigate(), and
// owned tabs are watched for popups (O3) and destruction (O7). UI thread.
#if BUILDFLAG(IS_MAC)
class AppTapePlaybackController;
#endif

class BrowserAutomationHost : public AutomationHost,
                              public ProfileObserver,
                              public LaneStatusObserver,
                              public TabStripModelObserver,
                              public BrowserTabStripTrackerDelegate,
                              public magican::menus::AutomationLink {
 public:
  BrowserAutomationHost();
  explicit BrowserAutomationHost(Driver driver);
  BrowserAutomationHost(const BrowserAutomationHost&) = delete;
  BrowserAutomationHost& operator=(const BrowserAutomationHost&) = delete;
  ~BrowserAutomationHost() override;

  // Called after the native automation service is listening with Phase 3 on.
  void StartWheel();

  // Browser-owned reservation for one native action. Keep it across posted
  // work and recheck it immediately before each event or direct action.
  class NativeWheelInput {
   public:
    NativeWheelInput(const NativeWheelInput&);
    NativeWheelInput& operator=(const NativeWheelInput&);
    ~NativeWheelInput();

   private:
    friend class BrowserAutomationHost;
    NativeWheelInput(base::WeakPtr<BrowserAutomationHost> host,
                     std::string lane,
                     TabKey tab,
                     content::WeakDocumentPtr document,
                     uint64_t revision);

    base::WeakPtr<BrowserAutomationHost> host_;
    std::string lane_;
    TabKey tab_;
    content::WeakDocumentPtr document_;
    uint64_t revision_;
  };

  std::optional<NativeWheelInput> PinNativeWheelInput(
      const std::string& lane,
      TabKey tab,
      content::RenderFrameHost& frame);
  // For direct actions that emit no Blink input. Use the result immediately.
  content::RenderFrameHost* ResolveNativeWheelInput(
      const NativeWheelInput& input) const;
  std::optional<NativeInputError> NativeInputTargetError(
      const std::string& lane,
      TabKey tab,
      content::RenderFrameHost* frame) const;
  // For Blink input, stamps this event's browser provenance and returns the
  // current widget to dispatch to immediately. A deferred dispatch must call
  // this again inside its task. Never dispatch if this returns nullptr.
  content::RenderWidgetHost* AuthorizeNativeWheelEvent(
      const NativeWheelInput& input,
      blink::WebInputEvent& event) const;

  // AutomationHost:
  LaneRegistry& registry() override;
  base::UnguessableToken PrepareTapePointerRelease(
      const LaneCommand& command) override;
  base::UnguessableToken PrepareTapeInputWitness(
      const LaneCommand& command) override;
  void PrepareTapeDocumentWitness(const LaneCommand& command) override;
  void ConfirmTapeDocumentWitness(const LaneCommand& command) override;
  void NoteTapeNativeScroll(const LaneCommand& command);
  void PrepareTapeNavigation(const LaneCommand& command,
                             const GURL& expected_url) override;
  void ConfirmTapeNavigation(
      const LaneCommand& command,
      const std::optional<base::UnguessableToken>& loader_id,
      bool require_loader_id = false) override;
  void CancelTapeNavigation(const LaneCommand& command) override;
  // The strip calls TakeWheelOnUserInput and RequestResume. It does not
  // release a hold.
  wheel::WheelController* wheel_controller() {
    return wheel_controller_.get();
  }
  void SetLessonTapeScope(int producer_tab,
                          const content::WeakDocumentPtr& producer_document,
                          const std::string& execution_id,
                          const std::string& lesson_id,
                          const std::string& tab_revision);
  std::optional<uint64_t> WheelMutationRevision(TabKey tab) const override;
  std::optional<TabKey> LiveTarget(std::string_view target_id) const override {
    return FindWheelHandoffTab(target_id);
  }
  std::optional<std::string> LiveRevision(const std::string& lane,
                                          TabKey tab) override;
  std::string LiveDocument(TabKey tab) const override;
  bool IsTabVisible(TabKey tab) const override;
  int ComposerBottomInset(TabKey tab) const override;
  bool HasNativeScroll() const override;
  PreparedNativeScroll PrepareNativeScroll(const std::string& lane,
                                           TabKey tab) override;
  bool HasNativeControls() const override;
  void PrepareNativeControl(const std::string& lane,
                            TabKey tab,
                            const std::string& selector,
                            NativeControlAction action,
                            PrepareNativeControlReply reply) override;
  void PreparePagePayment(const std::string& lane,
                          const std::string& execution_id,
                          const std::string& payment_ref,
                          const std::string& selector,
                          PagePaymentReply reply) override;
  void CommitPagePayment(const std::string& lane,
                         const std::string& execution_id,
                         const std::string& payment_ref,
                         const std::string& document_revision,
                         const std::string& action_revision,
                         int64_t permit_expires_at_ms,
                         PagePaymentCommitReply reply) override;
  void RetirePagePayment(const std::string& payment_ref) override;
  bool IsPagePaymentBlocked(TabKey tab) const override;
  std::string BrowserProduct() override;
  std::vector<TabTarget> ListTabs() override;
  std::vector<TabTarget> ListUnattachableOwned(
      const std::string& lane) override;
  ClosedTabLog& closed_tab_log() override;
  std::optional<TabTarget> FindTarget(std::string_view target_id) override;
  std::optional<TabTarget> CreateTab(const std::string& lane,
                                     const std::string& url,
                                     bool background) override;
  void ReleaseLaneSurface(const std::string& lane,
                          const std::vector<TabKey>& tabs) override;
  base::expected<TabTarget, BindRefusal> BindTab(
      const std::string& lane,
      int tab_id,
      std::string_view bind_ticket) override;
  void SetLanePresentation(const std::string& lane,
                           const LanePresentation& presentation) override;
  void EndLanePresentation(const std::string& lane) override;
  bool CloseTab(TabKey tab) override;
  bool CloseTabUnlessUserKeepsIt(TabKey tab) override;

  bool KeepWheelHeldTab(TabKey tab) const override;
  bool IsUserDrivingLane(const std::string& lane,
                         std::string_view execution_id) const override;
  std::unique_ptr<TabChannel> Attach(const TabTarget& target,
                                     TabChannelClient* client) override;
  void ReadSnapshotStructure(TabKey tab, SnapshotReply reply) override;
  bool ContextualAssistAvailable() override;
  bool TabManagementAvailable() override;
  bool CheckFirstDropNoteSource(const base::DictValue& params) override;
  void HandleTabManagementRequest(AutomationSession* session,
                                  BrowserLevelAction action,
                                  const base::DictValue& params,
                                  ControlReply reply) override;
  void ProbeContextualAssist(ControlReply reply) override;
  void CaptureTapeFrame(const std::string& lane,
                        const std::string& execution_id,
                        const std::optional<std::string>& target_id,
                        std::optional<int64_t> tape_receipt_id,
                        ControlReply reply) override;
  void CaptureContextualAssistTab(
      std::optional<ContextualAssistCaptureTarget> target,
      ControlReply reply) override;
  bool SetWhatsAppRing(std::string_view phase,
                       std::string_view call_id,
                       std::string_view reason) override;
  bool SetSyncEndpoint(std::string_view origin,
                       std::string_view token) override;
#if BUILDFLAG(IS_MAC)
  void HandleAppTapePlayback(AutomationSession* session,
                             BrowserLevelAction action,
                             const base::DictValue& params,
                             ControlReply reply) override;
#endif
  void OnControlSessionOpened(AutomationSession* session) override;
  void OnControlSessionClosed(AutomationSession* session) override;
  void OnSelectionSaveReceipt(const std::string& capture_id) override;
  void NoteLaneEnd(const std::string& lane,
                   bool keep_tabs,
                   const std::vector<TabKey>& to_close) override;
  void CutScopedSessions(const std::string& lane) override;
  void CutDelegatedSessions(const std::string& lane) override;
  std::optional<std::string> TargetIdFor(TabKey tab) const override;
  void OnScopedSessionOpened(AutomationSession* session) override;
  void OnScopedSessionClosed(AutomationSession* session) override;

  bool AcceptsLaneStatus(const LaneStatus& status) const override;
  bool PeerGrantReleaseAcknowledged(std::string_view request_id,
                                    const PeerGrant& grant,
                                    std::string_view outcome) override;

  // Contract v1.3, tab-less lanes (tabless_lanes.h).
  bool TablessAvailable() const override;
  TablessGrant GrantTablessLane(const std::string& lane) override;
  bool IsTablessLane(const std::string& lane) const override;
  void EndTablessLane(const std::string& lane) override;
  base::expected<TabTarget, TablessCreateError> CreateTablessTarget(
      const std::string& lane,
      const std::string& url,
      gfx::Size size) override;
  base::expected<TabTarget, std::string> PromoteTarget(
      const std::string& lane,
      std::string_view target_id,
      bool focus) override;
  base::ListValue ListTablessTargets() override;
  bool InLanePartition(TabKey tab) const override;
  // Contract v1.3.1, isolated visible lanes (tabless_lanes.h).
  bool IsolatedVisibleAvailable() const override;
  bool IsHeadless() const override;
  TablessGrant GrantIsolatedLane(const std::string& lane) override;
  bool IsIsolatedLane(const std::string& lane) const override;
  // SD7 for lane_partition.h's escape rule (review I3).
  bool LatestInputWasUser(content::WebContents* initiator) const;
  void HandOffPresentationTab(TabKey key);

  // magican::menus::AutomationLink:
  bool SendControlEvent(std::string_view method,
                        const base::DictValue& params) override;
  Profile* GetAutomationProfile() override;
  bool HasVerifiedControlConnection() const override;
  bool OwnsTab(content::WebContents& contents) const override;

  // ProfileObserver:
  void OnProfileWillBeDestroyed(Profile* profile) override;

  // Contract v1 §5.2, §9.3: X2's overlay asks for a control action after it
  // checked the click. `action` is stop, cancel, resume, done or
  // keep_trying. Sends Magican.executionControlRequested, with a fresh v4
  // requestId, to every control connection that said hello. Returns true
  // only when at least one connection queued it for writing; false when
  // none did or the requested action is stale or unavailable. With Wheel
  // enabled, Resume binds to the current revision of the clicked tab.
  // Clearing the overlay's pending button is the caller's. UI thread.
  bool RequestExecutionControl(std::string_view lane,
                               std::string_view execution_id,
                               std::string_view action,
                               std::optional<TabKey> source_tab = std::nullopt);
  bool SendPeerGrantRelease(std::string_view request_id,
                            const PeerGrant& grant);
  // The Composer installs the UI-sequence lookup of the exact, active
  // original document. The socket and Wheel gates remain here.
  using OriginalLessonFrameLookup =
      base::RepeatingCallback<content::RenderFrameHost*(std::string_view,
                                                        std::string_view,
                                                        std::string_view,
                                                        std::string_view)>;
  void SetOriginalLessonFrameLookup(OriginalLessonFrameLookup lookup);
  std::optional<OriginalLessonExecution> ReadOriginalLessonExecution(
      std::string_view stage_id,
      std::string_view lesson_id,
      std::string_view tab_revision,
      std::string_view scope_key) override;
  std::optional<TabTarget> BindTapeBranchSource(const std::string& lane,
                                                int window_id,
                                                int tab_id) override;
  std::string MintTapeBranchGrant(
      base::DictValue source,
      base::RepeatingCallback<bool()> still_current);
  std::string MintOriginalLessonGrant(base::DictValue expected,
                                      OriginalLessonDispatch dispatch);
  base::ScopedClosureRunner BindOriginalLessonExecution(
      content::RenderFrameHost& original,
      const OriginalLessonExecution& execution,
      const std::string& lesson_id,
      const std::string& tab_revision);
  // Whether a Magician control connection is open (else the overlay shows
  // its controls disabled).
  bool HasControlConnection() const { return !control_sessions_.empty(); }

  // UI thread. Notified on the first control session open and the last close.
  base::CallbackListSubscription AddControlConnectionObserver(
      base::RepeatingCallback<void(bool)> callback);

  // LaneStatusObserver: the group title's ⏸/✓ mark follows the run.
  void OnLaneStatusChanged(const LaneStatus& status) override;
  void OnLaneStatusCleared(const std::string& lane) override;
  void OnLaneRunOpened(const std::string& lane) override;
  void OnLaneRevoked(const std::string& lane) override;
  void OnLaneRunEnded(const std::string& lane) override;
  void OnTabControlChanged(TabKey tab) override;
  void OnTabLaneChanged(TabKey tab,
                        const std::optional<std::string>& lane) override;
  void StopLiveObservation(TabKey tab);
  void OnLaneConnectionsChanged(const std::string& lane, int live) override;

 private:
  friend class TablessLaneStore;
  friend class BrowserAutomationHostBrowserTest;
  base::OnceClosure before_snapshot_validation_for_testing_;

  friend class LatePopupBrowserTest;
  friend class TablessLanesBrowserTest;

  class TabWatcher;
  class PendingPopupWatcher;
  class PopupLineage;

  struct PreparedPagePayment {
    std::string lane;
    std::string execution_id;
    TabKey tab = 0;
    content::WeakDocumentPtr document;
    int64_t navigation_id = 0;
    std::string origin;
    std::string payment_ref;
    std::string document_revision;
    std::string action_revision;
    std::string payment_key;
    base::TimeTicks expiry;
    mojom::NativeControlTargetPtr target;
    mojom::NativePagePaymentTermsPtr terms;
  };

  struct PagePaymentBlock {
    std::string payment_ref;
    base::TimeTicks expiry;
  };

  void ClearPagePaymentBlockIfOwned(TabKey tab,
                                    std::string_view payment_ref);

  bool ShouldTrackBrowser(BrowserWindowInterface* browser) override;
  void OnTabStripModelChanged(
      TabStripModel* model,
      const TabStripModelChange& change,
      const TabStripSelectionChange& selection) override;

  void TabGroupedStateChanged(TabStripModel* model,
                              std::optional<tab_groups::TabGroupId> old_group,
                              std::optional<tab_groups::TabGroupId> new_group,
                              tabs::TabInterface* tab,
                              int index) override;

  bool SendExecutionControl(bool from_wheel,
                            std::string_view lane,
                            std::string_view execution_id,
                            ExecutionControlAction action,
                            std::string_view request_id);
  bool RecordLessonClick(const wheel::LessonTapeScope& scope,
                         const std::string& lane,
                         const std::string& request_id,
                         bool user_input_took_wheel);
  std::optional<TabKey> FindWheelHandoffTab(std::string_view target_id) const;
  std::optional<uint64_t> NativeWheelRevision(
      const std::string& lane,
      TabKey tab,
      content::RenderFrameHost& frame) const;

  // Where a lane's tabs open (contract v1 §4.1, automation_surface.js:1-17):
  // a window, and the lane's tab group in it when it has one. Made by the
  // lane's first new tab, forgotten by closeLane, and made again if its
  // window or group went away.
  struct LaneSurface {
    SessionID window = SessionID::InvalidValue();
    std::optional<tab_groups::TabGroupId> group;
    // `in_window`: the group sits in the owner's own window.
    bool in_owner_window = false;
    // A source-bound Branch must stop opening tabs if this window closes.
    bool source_window_required = false;
  };

  // The lane's surface window if it is still open; forgets a surface whose
  // window closed or whose group the user removed.
  BrowserWindowInterface* LiveSurfaceWindow(const std::string& lane);
  // Opens `url` in a new surface for `lane` and records it. With
  // `promoted`, inserts that contents instead (contract v1.3), in front
  // when `focus_tab`.
  content::WebContents* OpenInNewSurface(
      const std::string& lane,
      Profile* profile,
      const GURL& url,
      std::unique_ptr<content::WebContents> promoted = nullptr,
      bool focus_tab = false);
  // Puts `contents`' tab in a new group for `lane`, named and coloured.
  std::optional<tab_groups::TabGroupId> GroupNewTab(
      const std::string& lane,
      content::WebContents* contents);
  // A popup the lane claimed joins the lane's group when it opened in the
  // surface window (tabs.js:17-43).
  void JoinLaneGroup(const std::string& lane, tabs::TabInterface* tab);
  // The tab the owner had active in `opener`'s window, unless it is a task
  // tab.
  std::optional<TabKey> OwnerActiveTab(TabKey opener);
  // A task popup that opened in front of the owner's tab in their window
  // gives the owner their tab back (automation_surface.js:285-295).
  void ReturnOwnerTab(const std::string& lane,
                      tabs::TabInterface* popup,
                      std::optional<TabKey> owner_tab);
  // Renames the lane's group from its label and pushed status.
  void RetitleGroup(const std::string& lane);
  void TagTaskGroup(const std::string& lane);
  // The group label Magician gave the lane, or the Chat/Task default.
  std::string LabelOf(const std::string& lane) const;

  // A 1280x800 normal window of the profile, not shown yet.
  BrowserWindowInterface* CreateOwnWindow(Profile* profile);
  // An attachment to `tab` went away.
  void OnDetached(TabKey tab);
  void OnNoAiTabChanged(base::WeakPtr<content::WebContents> contents);
  bool IsTabPrivate(TabKey tab) const override;
  scoped_refptr<TabOutputCancellation> GetTabOutputCancellation(
      TabKey tab) override;
  scoped_refptr<TabOutputCancellation> GetSnapshotOutputCancellation() override;
  // The background-rendering check (rendering_probe.h) of an `in_window`
  // lane, on one of its attached tabs; a lane that fails moves to a window of
  // its own (automation_surface.js:212-248).
  void ProbeLane(const std::string& lane);
  void OnProbed(const std::string& lane,
                tab_groups::TabGroupId group,
                TabKey tab,
                RenderingProbeResult result);
  // `key` is in `group` in `window`, with a client attached.
  bool IsProbeable(TabKey key,
                   BrowserWindowInterface* window,
                   tab_groups::TabGroupId group);
  void RecheckInWindowLanes();
  void MoveLaneToOwnWindow(const std::string& lane);

  // The one profile automation works in: the original profile of the
  // startup (last used) profile, chosen once when the host is created, or on
  // first use if none was loaded then. It is pinned by path, so when macOS
  // unloads it on last-window close and the user reopens it, the reloaded
  // profile is the automation profile again; no other profile ever is. The
  // extension lived in a single profile (debugger_api.cc:181-192); tabs of
  // every other profile are invisible. Null while the profile is unloaded.
  Profile* AutomationProfile();
  // `contents`' tab if it is a regular tab of the automation profile.
  tabs::TabInterface* AutomatableTab(content::WebContents* contents);
  // The key of a regular tab or a tab-less target of the pinned automation
  // profile (tab handles are positive, tab-less keys negative).
  std::optional<TabKey> KeyFor(content::WebContents* contents) const;
  // The contents behind a key of either kind; null when it is gone.
  content::WebContents* ContentsFor(TabKey tab) const;
  // Records a visible tab whose contents lives in a lane slot (a promoted
  // target or its popup): a later contents swap must stay in that jar.
  void NoteLanePartitionTab(TabKey tab, content::WebContents* contents);
  // A lane-slot tab's contents is about to be replaced by `new_contents`
  // (TabInterface::RegisterWillDiscardContents). X1 C-2 R2.
  void OnLaneTabContentsReplacing(TabKey tab,
                                  content::WebContents* new_contents);
  // A tab-less target's page opened `key`: the lane claims it, or it closes.
  void OnTablessPopup(TabKey opener,
                      TabKey key,
                      content::WebContents* contents);
  // Contract v1.3.1: a tab for an isolated visible lane, in its own window
  // and slot partition. Null when the lane cannot open one; never a tab in
  // the user's jar.
  content::WebContents* CreateIsolatedTab(const std::string& lane,
                                          Profile* profile,
                                          const GURL& url);
  // Closes every tab of the automation profile whose contents lives in
  // `partition`, in any window (the slot of isolated `lane` at its end).
  // The lane's own tabs close now. A tab the user keeps
  // (tabless::KeptThroughClose) shows tabless::kCloseNoticeText and closes
  // after tabless::kCloseNoticeDelay (C1, 4 Dec 05:50).
  // `slot` and `generation` name the drain (X1 T5 r2 I-3): each notice is
  // keyed to it and does nothing once a later reservation of the slot came.
  void CloseTabsInPartition(content::StoragePartition* partition,
                            const std::string& lane,
                            int slot,
                            uint64_t generation);
  // Closes the kept tabs whose notice has run its delay, and re-arms. Each
  // close is bound to the noticed contents and the retiring partition
  // (tabless::DecideNoticeDelivery). Once a partition has no notice left,
  // any tab still in it is force-closed, so its slot drains.
  void CloseNoticedTabs();
  // Closes `tab` now, without its page's beforeunload or unload handlers
  // (the lane has ended and its jar is about to be wiped), as the tab-less
  // path destroys an offscreen target. Records no tab-restore entry.
  void ForceCloseTab(tabs::TabInterface* tab);
  // Force-closes every tab of the automation profile on `partition`.
  void ForceCloseTabsInPartition(
      const content::StoragePartitionConfig& partition);

  // The target for `contents` if the restricted client may see it.
  std::optional<TabTarget> TargetFor(content::WebContents* contents);
  void Watch(TabKey tab, content::WebContents* contents);
  void OnPopupOpened(TabKey opener,
                     content::RenderFrameHost* source_frame,
                     content::WebContents* popup);
  void TrackNestedPopup(const PendingPopupWatcher& opener,
                        content::WebContents* popup);
  void ScheduleLatePopupClose(PendingPopupWatcher& watched);
  void CloseLatePopup(base::WeakPtr<content::WebContents> contents, TabKey tab);
  void ExpireLatePopups();
  void VetoPopupCleanup(content::WebContents* contents);
  // Claims a popup that was opened before it had a tab, once it has one.
  void TryClaimPendingPopup(content::WebContents* popup);
  void ForgetPendingPopup(content::WebContents* popup);
  std::vector<std::unique_ptr<PendingPopupWatcher>>::iterator FindPendingPopup(
      content::WebContents* popup);
  // Cookie scope B2: a frame of `tab` committed `url`; an owned tab adds its
  // site to the lane.
  void OnNavigationCommitted(TabKey tab, const GURL& url);
  void OnPrimaryNavigationStarted(TabKey tab,
                                  int64_t navigation_id,
                                  const base::UnguessableToken& loader_id);
  void OnPrimaryNavigationCommitted(
      TabKey tab,
      int64_t navigation_id,
      bool succeeded,
      const base::UnguessableToken& loader_id);
  // Adds the sites every frame of `contents`' primary page shows now, for a
  // tab that joins a lane after its first commits (a claimed popup, a bound
  // tab).
  void RecordCurrentSites(TabKey tab, content::WebContents* contents);
  void OnContentsDestroyed(TabKey tab, bool replacement_pending);
  void CheckTabAfterContentsDestroyed(TabKey tab);
  // Records the DevTools id of a tab the lane just gained.
  void TrackOwnedTarget(const std::string& lane,
                        TabKey tab,
                        content::WebContents* contents);

  LaneRegistry registry_;
  ClosedTabLog closed_tab_log_;
  raw_ptr<Profile> profile_ = nullptr;
  base::FilePath profile_path_;
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{this};
  std::unique_ptr<wheel::WheelController> wheel_controller_;
  std::map<TabKey, std::unique_ptr<TabWatcher>> watchers_;
  std::map<std::string, PreparedPagePayment> prepared_page_payments_;
  std::map<TabKey, PagePaymentBlock> page_payment_blocked_tabs_;
  // Popups from owned tabs not yet in a tab strip; each knows its opener.
  std::vector<std::unique_ptr<PendingPopupWatcher>> pending_popups_;
  std::optional<BrowserTabStripTracker> popup_tab_tracker_;
  raw_ptr<const base::TickClock> popup_clock_;
  // The first control close per run fixes the cleanup disposition.
  std::set<std::string> noted_lane_ends_;
  bool moving_lane_surface_ = false;
  std::map<std::string, LaneSurface> surfaces_;
  // Magican.grantLane's label, surface and focus, by lane.
  std::map<std::string, LanePresentation> presentations_;
  // Live client attachments per tab.
  std::map<TabKey, int> attached_;
  base::RepeatingTimer recheck_timer_;
  // Magician control connections that said hello, in order.
  std::vector<raw_ptr<AutomationSession>> control_sessions_;
  OriginalLessonFrameLookup original_lesson_frame_lookup_;
  // Scoped connections that said hello with a lane. The observer is not
  // here: observeLane never sets the connection's lane, and cutting it
  // would drop traceEnd.
  std::vector<raw_ptr<AutomationSession>> lane_sessions_;
  base::RepeatingCallbackList<void(bool)> control_connection_observers_;
  std::unique_ptr<tabs_ui::TabManagement> tab_management_;
#if BUILDFLAG(IS_MAC)
  std::unique_ptr<AppTapePlaybackController> app_tape_playback_;
#endif
  // Contract v1.3. Null unless kMagicanTablessLanes is on (by default on
  // macOS). Destroyed first in the destructor, while its contents' watchers
  // can still run.
  std::unique_ptr<TablessLaneStore> tabless_;
  // Promoted tab-less keys and the tab keys they became, for attachments
  // made before the promotion (their detach callback names the old key).
  std::map<TabKey, TabKey> promoted_keys_;
  // Visible tabs in a lane slot's partition (X1 C-2).
  std::set<TabKey> lane_partition_tabs_;
  // Kept tabs of an ended isolated lane, showing the closing notice. The
  // timer dies with the host, so browser shutdown drops a pending close.
  tabless::CloseNotices close_notices_;
  // What each noticed tab's close is bound to (X1 T5 r1 I-3).
  struct NoticeTarget {
    NoticeTarget(base::WeakPtr<content::WebContents> contents,
                 content::StoragePartitionConfig partition,
                 int slot,
                 uint64_t generation);
    NoticeTarget(const NoticeTarget&);
    NoticeTarget& operator=(const NoticeTarget&);
    ~NoticeTarget();

    base::WeakPtr<content::WebContents> contents;
    content::StoragePartitionConfig partition;
    // The drain the notice belongs to (X1 T5 r2 I-3).
    int slot = 0;
    uint64_t generation = 0;
  };
  std::map<TabKey, NoticeTarget> notice_targets_;
  base::OneShotTimer close_notice_timer_;
  base::CallbackListSubscription no_ai_tab_subscription_;
  base::WeakPtrFactory<BrowserAutomationHost> weak_factory_{this};
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_BROWSER_AUTOMATION_HOST_H_
